/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/recomp.h"

#include <stdio.h>
#include <string.h>

#include "wii/recomp.h"
#include "wii/recomp_mem.h"

static const wii_recomp_ops s_ops = {
   (uint32_t) (uintptr_t) &wii_recomp_load,
   (uint32_t) (uintptr_t) &wii_recomp_store,
   (uint32_t) (uintptr_t) &wii_recomp_execute,
   (uint32_t) (uintptr_t) &wii_recomp_fp,
};

static vm_recomp_entry *
find_entry(vm_recomp *recomp, uint32_t pc)
{
   const unsigned start = (pc >> 2) & (VM_RECOMP_HASH_SIZE - 1u);

   for (unsigned probe = 0; probe < VM_RECOMP_HASH_SIZE; probe++) {
      vm_recomp_entry *entry =
         recomp->buckets[(start + probe) & (VM_RECOMP_HASH_SIZE - 1u)];
      if (!entry) {
         return NULL;
      }
      if (entry->pc == pc) {
         return entry;
      }
   }
   return NULL;
}

static bool
insert_entry(vm_recomp *recomp, vm_recomp_entry *entry)
{
   const unsigned start = (entry->pc >> 2) & (VM_RECOMP_HASH_SIZE - 1u);

   for (unsigned probe = 0; probe < VM_RECOMP_HASH_SIZE; probe++) {
      const unsigned index =
         (start + probe) & (VM_RECOMP_HASH_SIZE - 1u);
      if (!recomp->buckets[index]) {
         recomp->buckets[index] = entry;
         return true;
      }
   }
   return false;
}

/** @brief Add @p count executions of @p word to an operation table. */
static bool
count_op(vm_recomp_op_count *table, unsigned slots, uint32_t word,
         uint64_t count)
{
   const uint32_t key = wii_recomp_op_key(word);
   const unsigned start = (key * 2654435761u) >> 25;

   for (unsigned probe = 0; probe < slots; probe++) {
      vm_recomp_op_count *slot = &table[(start + probe) % slots];
      if (slot->count == 0) {
         slot->key = key;
         slot->word = word;
         slot->count = count;
         return true;
      }
      if (slot->key == key) {
         slot->count += count;
         return true;
      }
   }
   return false;
}

bool
vm_recomp_init(vm_recomp *recomp, wii_cpu *cpu, vm_codegen *codegen)
{
   if (!recomp || !cpu || !codegen || !codegen->base) {
      return false;
   }
   memset(recomp, 0, sizeof(*recomp));
   recomp->cpu = cpu;
   recomp->codegen = codegen;
   return true;
}

/**
 * @brief Emit @p block, shortening it to the first instruction the emitter
 *        cannot write.
 *
 * @return true with `emitter` holding the code, false if not even the first
 *         instruction can be emitted.
 */
static bool
emit_prefix(vm_recomp *recomp, wii_recomp_block *block,
            wii_recomp_emitter *emitter)
{
   for (unsigned attempt = 0; attempt < 3 && block->count > 0; attempt++) {
      wii_recomp_emitter_init(emitter, recomp->scratch,
                              WII_ARRAY_SIZE(recomp->scratch));
      if (wii_recomp_emit_block(emitter, block, &s_ops) && !emitter->overflow) {
         return true;
      }
      if (emitter->failed_index >= block->count) {
         /* The exit failed; drop the last instruction and retry. */
         block->count--;
      } else {
         block->count = emitter->failed_index;
      }
      block->next_pc = block->start_pc + block->count * 4u;
      block->end = WII_RECOMP_END_EXTERNAL;
      block->target_known = false;
      recomp->stats.truncated++;
   }
   return false;
}

/** @brief Compile the block at @p pc, or remember that there is none. */
static vm_recomp_entry *
compile(vm_recomp *recomp, uint32_t pc)
{
   wii_cpu *cpu = recomp->cpu;
   vm_recomp_entry *entry;
   wii_recomp_block block;
   wii_recomp_emitter emitter;
   size_t bytes;
   void *code;

   if (recomp->full || recomp->count >= VM_RECOMP_MAX_BLOCKS) {
      recomp->full = true;
      return NULL;
   }

   entry = &recomp->entries[recomp->count];
   memset(entry, 0, sizeof(*entry));
   entry->pc = pc;

   if (wii_recomp_discover(cpu->memory, pc, &block) &&
       emit_prefix(recomp, &block, &emitter)) {
      bytes = emitter.count * sizeof(recomp->scratch[0]);
      if (!vm_codegen_open(recomp->codegen)) {
         recomp->full = true;
         return NULL;
      }
      code = vm_codegen_alloc(recomp->codegen, bytes, 64);
      if (!code) {
         (void) vm_codegen_close(recomp->codegen);
         recomp->full = true;
         return NULL;
      }
      memcpy(code, recomp->scratch, bytes);
      if (!vm_codegen_close(recomp->codegen)) {
         recomp->full = true;
         return NULL;
      }
      entry->code = code;
      entry->instructions = (uint16_t) block.count;
      entry->native = (uint16_t) emitter.native_count;
      recomp->stats.compiled++;
      recomp->stats.code_bytes += (uint32_t) bytes;
   } else {
      /* Nothing to emit here (an unknown encoding, or unreadable memory):
       * remember that, so later visits go straight to the interpreter. */
      recomp->stats.uncompilable++;
   }

   if (!insert_entry(recomp, entry)) {
      recomp->full = true;
      return NULL;
   }
   recomp->count++;
   return entry;
}

/** @brief Run one interpreter step and count it. */
static void
interpret_one(vm_recomp *recomp, uint64_t *reason)
{
   wii_cpu *cpu = recomp->cpu;
   uint32_t word = 0;

   (void) wii_mem_read(cpu->memory, cpu->pc, 4, &word);
   (void) wii_cpu_step(cpu);
   recomp->blocks_run++;
   recomp->instructions++;
   recomp->stats.interpreted++;
   (*reason)++;
   if (!count_op(recomp->stats.interp_ops, VM_RECOMP_OP_SLOTS, word, 1)) {
      recomp->stats.interp_ops_dropped++;
   }
}

bool
vm_recomp_step(vm_recomp *recomp)
{
   wii_cpu *cpu;
   vm_recomp_entry *entry;

   if (!recomp || !recomp->cpu || !recomp->codegen ||
       recomp->cpu->halt != WII_HALT_NONE) {
      return false;
   }

   cpu = recomp->cpu;
   entry = find_entry(recomp, cpu->pc);
   if (!entry) {
      entry = compile(recomp, cpu->pc);
      if (!entry) {
         interpret_one(recomp, &recomp->stats.interp_full);
         return true;
      }
   }
   entry->runs++;
   if (!entry->code) {
      interpret_one(recomp, &recomp->stats.interp_no_block);
      return true;
   }

   /* Tick first, as wii_cpu_step does, so an interrupt the tick raises is
    * delivered before the block runs. */
   if (cpu->tick) {
      cpu->tick(cpu->tick_ctx);
   }
   if (cpu->halt != WII_HALT_NONE) {
      return true;
   }

   /* The same delivery conditions as wii_cpu_step; the step itself takes the
    * exception. */
   if (cpu->guest_mode && !cpu->in_irq && cpu->irq &&
       (cpu->msr & WII_MSR_EE) && wii_irq_pending(cpu->irq)) {
      interpret_one(recomp, &recomp->stats.interp_event);
      return true;
   }
   if (cpu->guest_mode && cpu->dec_pending && (cpu->msr & WII_MSR_EE)) {
      interpret_one(recomp, &recomp->stats.interp_event);
      return true;
   }

   ((void (*)(wii_cpu *)) entry->code)(cpu);
   recomp->blocks_run++;
   recomp->instructions += entry->instructions;
   recomp->stats.native += entry->native;
   recomp->stats.helper += (uint32_t) (entry->instructions - entry->native);
   cpu->instructions += entry->instructions;
   cpu->tb += entry->instructions;
   if (cpu->guest_mode && cpu->dec > 0) {
      if (cpu->dec > entry->instructions) {
         cpu->dec -= entry->instructions;
      } else {
         cpu->dec = 0;
         cpu->dec_pending = true;
      }
   }
   return true;
}

/** @brief Append `name=count` pairs for the @p top largest table entries. */
static size_t
append_top(char *out, size_t size, size_t used, const char *label,
           const vm_recomp_op_count *table, unsigned slots, unsigned top)
{
   bool taken[256];
   int written;

   memset(taken, 0, sizeof(taken));
   written = snprintf(out + used, used < size ? size - used : 0, "%s", label);
   used += written > 0 ? (size_t) written : 0;

   for (unsigned n = 0; n < top; n++) {
      unsigned best = slots;

      for (unsigned i = 0; i < slots; i++) {
         if (!taken[i] && table[i].count != 0 &&
             (best == slots || table[i].count > table[best].count)) {
            best = i;
         }
      }
      if (best == slots) {
         break;
      }
      taken[best] = true;
      written = snprintf(out + used, used < size ? size - used : 0,
                         " %s=%llu", wii_recomp_name(table[best].word),
                         (unsigned long long) table[best].count);
      used += written > 0 ? (size_t) written : 0;
   }
   written = snprintf(out + used, used < size ? size - used : 0, "\n");
   used += written > 0 ? (size_t) written : 0;
   return used;
}

size_t
vm_recomp_summary(const vm_recomp *recomp, unsigned top, char *out, size_t size)
{
   /* Helper operations: the words of each executed block, weighted by its
    * run count. Static so the guest thread's stack stays small. */
   static vm_recomp_op_count helper_ops[256];
   const vm_recomp_stats *stats;
   uint64_t total;
   unsigned native_pct;
   size_t used;
   int written;

   if (!recomp || !out || size == 0) {
      return 0;
   }
   if (top > 16) {
      top = 16;
   }
   stats = &recomp->stats;
   total = stats->native + stats->helper + stats->interpreted;
   native_pct = total ? (unsigned) (stats->native * 10000u / total) : 0;

   written = snprintf(out, size,
                      "recomp native=%llu helper=%llu interpreted=%llu "
                      "native_pct=%u.%02u no_block=%llu events=%llu full=%llu "
                      "blocks=%u truncated=%u uncompilable=%u code_kb=%u\n",
                      (unsigned long long) stats->native,
                      (unsigned long long) stats->helper,
                      (unsigned long long) stats->interpreted,
                      native_pct / 100u, native_pct % 100u,
                      (unsigned long long) stats->interp_no_block,
                      (unsigned long long) stats->interp_event,
                      (unsigned long long) stats->interp_full,
                      stats->compiled, stats->truncated, stats->uncompilable,
                      stats->code_bytes / 1024u);
   used = written > 0 ? (size_t) written : 0;

   memset(helper_ops, 0, sizeof(helper_ops));
   for (unsigned i = 0; i < recomp->count; i++) {
      const vm_recomp_entry *entry = &recomp->entries[i];

      if (!entry->code || entry->runs == 0) {
         continue;
      }
      for (unsigned n = 0; n < entry->instructions; n++) {
         uint32_t word = 0;

         if (wii_mem_read(recomp->cpu->memory, entry->pc + n * 4u, 4, &word) &&
             !wii_recomp_is_native(word)) {
            (void) count_op(helper_ops, WII_ARRAY_SIZE(helper_ops), word,
                            entry->runs);
         }
      }
   }

   used = append_top(out, size, used, "recomp_helper", helper_ops,
                     WII_ARRAY_SIZE(helper_ops), top);
   used = append_top(out, size, used, "recomp_interp", stats->interp_ops,
                     VM_RECOMP_OP_SLOTS, top);
   return used < size ? used : size - 1u;
}
