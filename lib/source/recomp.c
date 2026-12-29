/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/recomp.h"

#include <stdio.h>
#include <string.h>

#include <coreinit/time.h>

#include "wii/recomp.h"
#include "wii/recomp_mem.h"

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
   if (!recomp || !cpu || !cpu->memory || !codegen || !codegen->base) {
      return false;
   }
   memset(recomp, 0, sizeof(*recomp));
   recomp->cpu = cpu;
   recomp->codegen = codegen;
   recomp->ops = (wii_recomp_ops) {
      .load = (uint32_t) (uintptr_t) &wii_recomp_load,
      .store = (uint32_t) (uintptr_t) &wii_recomp_store,
      .execute = (uint32_t) (uintptr_t) &wii_recomp_execute,
      .fp = (uint32_t) (uintptr_t) &wii_recomp_fp,
      .ram_table = (uint32_t) (uintptr_t) recomp->ram_table,
      /* Zero restores the plain code, to rule the emitter's shortcuts out. */
      .optimise = WII_RECOMP_OPT_ALL,
      .jump_table = (uint32_t) (uintptr_t) recomp->jumps,
   };
   wii_recomp_jump_table_clear(recomp->jumps);
   wii_recomp_ram_table_init(recomp->ram_table, cpu->memory,
                             (uint32_t) (uintptr_t) cpu->memory->mem1,
                             (uint32_t) (uintptr_t) cpu->memory->mem2);
   cpu->code_map = &recomp->code_map;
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
            wii_recomp_emitter *emitter, uint32_t *run_counter)
{
   for (unsigned attempt = 0; attempt < 3 && block->count > 0; attempt++) {
      wii_recomp_emitter_init(emitter, recomp->scratch,
                              WII_ARRAY_SIZE(recomp->scratch));
      emitter->run_counter = (uint32_t) (uintptr_t) run_counter;
      if (wii_recomp_emit_block(emitter, block, &recomp->ops) && !emitter->overflow) {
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

/** @brief Point the chain slot @p slot at @p target's chain entry. */
static void
link_slot(vm_recomp *recomp, uint32_t *slot, const vm_recomp_entry *target)
{
   uint32_t word;

   if (wii_recomp_link_word((uint32_t) (uintptr_t) slot,
                            (uint32_t) (uintptr_t) target->chain, &word)) {
      *slot = word;
      vm_codegen_dirty(recomp->codegen, slot, sizeof(*slot));
      recomp->stats.links++;
   }
}

/**
 * @brief Link the new block's exits, and earlier exits that wait for it.
 *
 * Called while the code area is writable; link_slot notes the older blocks'
 * patched slots, so vm_codegen_close flushes them with the new block.
 */
static void
link_block(vm_recomp *recomp, vm_recomp_entry *entry,
           const wii_recomp_emitter *emitter)
{
   uint32_t *code = entry->code;

   for (unsigned i = 0; i < emitter->exit_count; i++) {
      uint32_t *slot = code + emitter->exits[i].index;
      const uint32_t target_pc = emitter->exits[i].target;
      const vm_recomp_entry *target = find_entry(recomp, target_pc);

      if (target_pc == entry->pc) {
         target = entry; /* a loop back to its own start */
      }
      if (target) {
         if (target->chain) {
            link_slot(recomp, slot, target);
         }
         /* A known address without code stays an exit to the dispatcher. */
      } else if (recomp->pending_count < VM_RECOMP_MAX_PENDING) {
         recomp->pending[recomp->pending_count].target = target_pc;
         recomp->pending[recomp->pending_count].slot = slot;
         recomp->pending_count++;
      } else {
         recomp->stats.links_dropped++;
      }
   }

   for (unsigned i = 0; i < recomp->pending_count;) {
      if (recomp->pending[i].target == entry->pc) {
         link_slot(recomp, recomp->pending[i].slot, entry);
         recomp->pending[i] = recomp->pending[--recomp->pending_count];
      } else {
         i++;
      }
   }
}

/** @brief Drop the pending links that wait for @p pc (no code there). */
static void
drop_pending(vm_recomp *recomp, uint32_t pc)
{
   for (unsigned i = 0; i < recomp->pending_count;) {
      if (recomp->pending[i].target == pc) {
         recomp->pending[i] = recomp->pending[--recomp->pending_count];
      } else {
         i++;
      }
   }
}

/**
 * @brief Empty the full cache: drop every block, link and pending exit and
 *        reuse the code area from its start.
 *
 * Only called from the dispatcher, between block calls, so no generated code
 * is running. Old code is never reached again: the hash no longer finds it
 * and every chain slot that pointed at it was in dropped code. The dropped
 * blocks' run counts go into the stats so the summary keeps its totals.
 */
static void
flush(vm_recomp *recomp)
{
   vm_recomp_stats *stats = &recomp->stats;

   for (unsigned i = 0; i < recomp->count; i++) {
      const vm_recomp_entry *entry = &recomp->entries[i];

      if (entry->code) {
         stats->flushed_native += (uint64_t) entry->runs * entry->native;
         stats->flushed_helper += (uint64_t) entry->runs *
                                  (uint32_t) (entry->instructions - entry->native);
         stats->flushed_block_runs += entry->runs;
      }
   }
   memset(recomp->buckets, 0, sizeof(recomp->buckets));
   wii_recomp_jump_table_clear(recomp->jumps);
   recomp->count = 0;
   recomp->pending_count = 0;
   recomp->full = false;
   vm_codegen_reset(recomp->codegen);
   wii_code_map_clear(&recomp->code_map);
   stats->flushes++;
}

/**
 * @brief The guest invalidated lines that have blocks: drop every block if
 *        the code there is no longer what they were made from.
 */
static void
check_code(vm_recomp *recomp)
{
   for (unsigned i = 0; i < recomp->count; i++) {
      const vm_recomp_entry *entry = &recomp->entries[i];
      const unsigned span = entry->instructions + WII_CODE_MAP_LOOKAHEAD;

      if (wii_code_map_is_stale(&recomp->code_map, entry->pc, span) &&
          wii_recomp_code_hash(recomp->cpu, entry->pc, span) != entry->source) {
         flush(recomp);
         recomp->stats.code_changes++;
         return;
      }
   }
   recomp->code_map.stale = false;
}

/** @brief The FPSCR that C code on this thread runs with. */
static uint32_t
host_fpscr(void)
{
   union { double value; uint32_t words[2]; } raw;

   __asm__ volatile("mffs %0" : "=d"(raw.value));
   return raw.words[1];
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
      flush(recomp);
   }

   recomp->ops.native_fp =
      recomp->fp_traps ? 0 : WII_RECOMP_NATIVE_FP | WII_RECOMP_NATIVE_PS |
                             (host_fpscr() & 0xFu);

   entry = &recomp->entries[recomp->count];
   memset(entry, 0, sizeof(*entry));
   entry->pc = pc;

   if (wii_recomp_discover_cached(cpu, pc, &block) &&
       emit_prefix(recomp, &block, &emitter, &entry->runs)) {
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
      entry->code = code;
      entry->chain = (uint32_t *) code + emitter.chain_entry;
      link_block(recomp, entry, &emitter);
      if (!vm_codegen_close(recomp->codegen)) {
         entry->code = NULL;
         entry->chain = NULL;
         recomp->full = true;
         return NULL;
      }
      entry->instructions = (uint16_t) block.count;
      entry->native = (uint16_t) emitter.native_count;
      entry->words = (uint16_t) emitter.count;
      recomp->stats.compiled++;
      recomp->stats.code_bytes += (uint32_t) bytes;
   } else {
      /* Nothing to emit here (an unknown encoding, or unreadable memory):
       * remember that, so later visits go straight to the interpreter. */
      recomp->stats.uncompilable++;
      drop_pending(recomp, pc);
   }

   entry->source = wii_recomp_code_hash(cpu, pc, entry->instructions + WII_CODE_MAP_LOOKAHEAD);
   wii_code_map_add(&recomp->code_map, pc, entry->instructions + WII_CODE_MAP_LOOKAHEAD);
   if (!insert_entry(recomp, entry)) {
      recomp->full = true;
      return NULL;
   }
   recomp->count++;
   return entry;
}

/** @brief Run one interpreter step, or a polling idle loop once, and count it. */
static void
interpret_one(vm_recomp *recomp, uint64_t *reason)
{
   wii_cpu *cpu = recomp->cpu;
   uint32_t word = 0;

   wii_profile_enter(&cpu->mark, WII_PROFILE_INTERPRET);
   (void) wii_mem_read(cpu->memory, cpu->pc, 4, &word);
   const unsigned steps = wii_cpu_step_unblocked(cpu);
   recomp->instructions += steps;
   recomp->stats.interpreted += steps;
   *reason += steps;
   if (!count_op(recomp->stats.interp_ops, VM_RECOMP_OP_SLOTS, word, 1)) {
      recomp->stats.interp_ops_dropped++;
   }
}

bool
vm_recomp_step(vm_recomp *recomp)
{
   wii_cpu *cpu;
   vm_recomp_entry *entry;
   int32_t budget;
   uint32_t executed;

   if (!recomp || !recomp->cpu || !recomp->codegen ||
       recomp->cpu->halt != WII_HALT_NONE) {
      return false;
   }

   cpu = recomp->cpu;
   wii_profile_enter(&cpu->mark, WII_PROFILE_DISPATCH);
   if (!recomp->fp_traps && (cpu->fpscr & WII_RECOMP_FPSCR_ENABLES) != 0) {
      /* The guest wants FP exceptions, which only the interpreter raises:
       * drop the native arithmetic for the rest of the run. */
      recomp->fp_traps = true;
      flush(recomp);
   }
   if (recomp->code_map.stale) {
      check_code(recomp);
   }
   entry = find_entry(recomp, cpu->pc);
   if (!entry) {
      const OSTime start = OSGetSystemTime();
      wii_profile_enter(&cpu->mark, WII_PROFILE_COMPILE);
      entry = compile(recomp, cpu->pc);
      wii_profile_enter(&cpu->mark, WII_PROFILE_DISPATCH);
      recomp->stats.compile_time += OSGetSystemTime() - start;
      if (!entry) {
         interpret_one(recomp, &recomp->stats.interp_full);
         return true;
      }
   }
   if (!entry->code) {
      entry->runs++;
      interpret_one(recomp, &recomp->stats.interp_no_block);
      return true;
   }

   /* Tick first, as wii_cpu_step does, so an interrupt the tick raises is
    * delivered before the block runs. */
   if (cpu->tick) {
      wii_profile_enter(&cpu->mark, WII_PROFILE_DEVICES);
      cpu->tick(cpu->tick_ctx);
      wii_profile_enter(&cpu->mark, WII_PROFILE_DISPATCH);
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

   /* Chain until the budget runs out; stop near the decrementer so it is
    * delivered no later than at block granularity, as before chaining. */
   budget = VM_RECOMP_CHAIN_BUDGET;
   if (wii_cpu_instructions_to_decrementer(cpu) < (uint32_t) budget) {
      budget = (int32_t) wii_cpu_instructions_to_decrementer(cpu);
   }
   cpu->recomp_budget = budget;
   /* A chain that returns here at an indirect branch finds this block by
    * itself the next time. */
   {
      wii_recomp_jump *jump = &recomp->jumps[wii_recomp_jump_slot(entry->pc)];

      jump->pc = entry->pc;
      jump->chain = (uint32_t) (uintptr_t) entry->chain;
   }
   wii_profile_enter_detail(&cpu->mark, WII_PROFILE_NATIVE, entry->pc);
   ((void (*)(wii_cpu *)) entry->code)(cpu);
   wii_profile_enter(&cpu->mark, WII_PROFILE_DISPATCH);
   executed = (uint32_t) (budget - cpu->recomp_budget);

   recomp->stats.dispatches++;
   recomp->instructions += executed;
   cpu->instructions += executed;
   wii_cpu_advance(cpu, executed);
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
   uint64_t native = 0;
   uint64_t helper = 0;
   uint64_t block_runs = 0;
   uint64_t total;
   unsigned native_pct;
   unsigned chain_x10;
   size_t used;
   int written;

   if (!recomp || !out || size == 0) {
      return 0;
   }
   if (top > 16) {
      top = 16;
   }
   stats = &recomp->stats;
   native = stats->flushed_native;
   helper = stats->flushed_helper;
   block_runs = stats->flushed_block_runs;
   for (unsigned i = 0; i < recomp->count; i++) {
      const vm_recomp_entry *entry = &recomp->entries[i];

      if (entry->code) {
         native += (uint64_t) entry->runs * entry->native;
         helper += (uint64_t) entry->runs *
                   (uint32_t) (entry->instructions - entry->native);
         block_runs += entry->runs;
      }
   }
   total = native + helper + stats->interpreted;
   native_pct = total ? (unsigned) (native * 10000u / total) : 0;
   chain_x10 = stats->dispatches
      ? (unsigned) (block_runs * 10u / stats->dispatches) : 0;

   written = snprintf(out, size,
                      "recomp native=%llu helper=%llu interpreted=%llu "
                      "native_pct=%u.%02u dispatches=%llu chain=%u.%u "
                      "links=%u no_block=%llu events=%llu full=%llu "
                      "flushes=%u code_changes=%u blocks=%u truncated=%u uncompilable=%u code_kb=%u "
                      "compile_ms=%llu fp_traps=%u\n",
                      (unsigned long long) native,
                      (unsigned long long) helper,
                      (unsigned long long) stats->interpreted,
                      native_pct / 100u, native_pct % 100u,
                      (unsigned long long) stats->dispatches,
                      chain_x10 / 10u, chain_x10 % 10u, stats->links,
                      (unsigned long long) stats->interp_no_block,
                      (unsigned long long) stats->interp_event,
                      (unsigned long long) stats->interp_full,
                      stats->flushes, stats->code_changes, stats->compiled, stats->truncated, stats->uncompilable,
                      stats->code_bytes / 1024u,
                      (unsigned long long) OSTicksToMilliseconds(stats->compile_time),
                      recomp->fp_traps ? 1u : 0u);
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

size_t
vm_recomp_hot_blocks(const vm_recomp *recomp, unsigned top, char *out, size_t size)
{
   uint64_t work = 0;
   uint64_t guest = 0;
   uint64_t last_work = UINT64_MAX;
   unsigned last_index = 0;
   size_t used = 0;

   for (unsigned i = 0; i < recomp->count; i++) {
      const vm_recomp_entry *entry = &recomp->entries[i];
      if (entry->code) {
         work += (uint64_t) entry->runs * entry->words;
         guest += (uint64_t) entry->runs * entry->instructions;
      }
   }
   const unsigned ratio = guest ? (unsigned) (work * 100u / guest) : 0;
   int written = snprintf(out, size, "blocks host_per_guest=%u.%02u\n", ratio / 100u,
                          ratio % 100u);
   used = written > 0 ? (size_t) written : 0;
   for (unsigned n = 0; n < top && n < 64u && work != 0 && used < size; n++) {
      const vm_recomp_entry *best = NULL;
      unsigned best_index = 0;
      uint64_t best_work = 0;

      for (unsigned i = 0; i < recomp->count; i++) {
         const vm_recomp_entry *entry = &recomp->entries[i];
         const uint64_t entry_work = (uint64_t) entry->runs * entry->words;

         if (!entry->code || entry_work == 0 || entry_work > last_work ||
             (entry_work == last_work && i <= last_index)) {
            continue;
         }
         if (!best || entry_work > best_work) {
            best = entry;
            best_work = entry_work;
            best_index = i;
         }
      }
      if (!best) {
         break;
      }
      last_work = best_work;
      last_index = best_index;
      const unsigned share = (unsigned) (best_work * 10000u / work);
      written = snprintf(out + used, size - used,
                         "block %08X share=%u.%02u%% runs=%u guest=%u native=%u host=%u\n",
                         (unsigned) best->pc, share / 100u, share % 100u,
                         (unsigned) best->runs, best->instructions, best->native, best->words);
      used += written > 0 ? (size_t) written : 0;
   }
   return used < size ? used : size - 1u;
}
