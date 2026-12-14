/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/recomp.h"

#include <string.h>

#include "wii/recomp.h"
#include "wii/recomp_emit.h"
#include "wii/recomp_mem.h"

static const wii_recomp_ops s_ops = {
   (uint32_t) (uintptr_t) &wii_recomp_load,
   (uint32_t) (uintptr_t) &wii_recomp_store,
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

bool
vm_recomp_step(vm_recomp *recomp)
{
   wii_cpu *cpu;
   vm_recomp_entry *entry;
   wii_recomp_block block;
   uint32_t words[WII_RECOMP_MAX_CODE_WORDS];
   wii_recomp_emitter emitter;
   size_t bytes;
   void *code;

   if (!recomp || !recomp->cpu || !recomp->codegen ||
       recomp->cpu->halt != WII_HALT_NONE) {
      return false;
   }

   cpu = recomp->cpu;
   entry = find_entry(recomp, cpu->pc);
   if (!entry) {
      if (recomp->count >= VM_RECOMP_MAX_BLOCKS ||
          !wii_recomp_discover(cpu->memory, cpu->pc, &block) ||
          block.count == 0) {
         goto interpret_one;
      }

      wii_recomp_emitter_init(&emitter, words, WII_ARRAY_SIZE(words));
      if (!wii_recomp_emit_block(&emitter, &block, &s_ops) ||
          emitter.overflow) {
         goto interpret_one;
      }
      bytes = emitter.count * sizeof(words[0]);

      if (!vm_codegen_open(recomp->codegen)) {
         goto interpret_one;
      }
      code = vm_codegen_alloc(recomp->codegen, bytes, 64);
      if (!code) {
         (void) vm_codegen_close(recomp->codegen);
         goto interpret_one;
      }
      memcpy(code, words, bytes);
      if (!vm_codegen_close(recomp->codegen)) {
         goto interpret_one;
      }

      entry = &recomp->entries[recomp->count];
      entry->pc = block.start_pc;
      entry->code = code;
      entry->instructions = block.count;
      if (!insert_entry(recomp, entry)) {
         goto interpret_one;
      }
      recomp->count++;
   }

   if (cpu->tick) {
      cpu->tick(cpu->tick_ctx);
   }
   if (cpu->halt != WII_HALT_NONE) {
      return true;
   }
   if (cpu->guest_mode && cpu->irq && (cpu->msr & WII_MSR_EE) &&
       wii_irq_pending(cpu->irq)) {
      (void) wii_cpu_step(cpu);
      return true;
   }
   if (cpu->guest_mode && cpu->dec_pending && (cpu->msr & WII_MSR_EE)) {
      (void) wii_cpu_step(cpu);
      return true;
   }

   ((void (*)(wii_cpu *)) entry->code)(cpu);
   recomp->blocks_run++;
   recomp->instructions += entry->instructions;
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

interpret_one:
   (void) wii_cpu_step(cpu);
   recomp->blocks_run++;
   recomp->instructions++;
   return true;
}
