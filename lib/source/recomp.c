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
   for (unsigned i = 0; i < recomp->count; i++) {
      if (recomp->entries[i].pc == pc) {
         return &recomp->entries[i];
      }
   }
   return NULL;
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
         return false;
      }

      wii_recomp_emitter_init(&emitter, words, WII_ARRAY_SIZE(words));
      if (!wii_recomp_emit_block(&emitter, &block, &s_ops) ||
          emitter.overflow) {
         return false;
      }
      bytes = emitter.count * sizeof(words[0]);

      if (!vm_codegen_open(recomp->codegen)) {
         return false;
      }
      code = vm_codegen_alloc(recomp->codegen, bytes, 64);
      if (!code) {
         (void) vm_codegen_close(recomp->codegen);
         return false;
      }
      memcpy(code, words, bytes);
      if (!vm_codegen_close(recomp->codegen)) {
         return false;
      }

      entry = &recomp->entries[recomp->count++];
      entry->pc = block.start_pc;
      entry->code = code;
      entry->instructions = block.count;
   }

   ((void (*)(wii_cpu *)) entry->code)(cpu);
   recomp->blocks_run++;
   recomp->instructions += entry->instructions;
   cpu->instructions += entry->instructions;
   cpu->tb += entry->instructions;
   return true;
}
