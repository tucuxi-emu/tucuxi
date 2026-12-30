/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/recomp_mem.h"

#include <string.h>

#include "wii/pipe.h"
#include "wii/recomp_emit.h"

static void
map_bank(uint32_t *table, uint32_t guest, size_t size, uint32_t host)
{
   for (uint32_t page = 0; page < (uint32_t) (size >> 23); page++) {
      table[(guest >> 23) + page] = host - guest;
   }
}

void
wii_recomp_ram_table_init(uint32_t *table, const wii_memory *memory,
                          uint32_t host_mem1, uint32_t host_mem2)
{
   if (!table || !memory) {
      return;
   }
   memset(table, 0, WII_RECOMP_RAM_ENTRIES * sizeof(*table));
   map_bank(table, WII_MEM1_BASE, memory->mem1_size, host_mem1);
   map_bank(table, WII_MEM1_UNC_BASE, memory->mem1_size, host_mem1);
   map_bank(table, WII_MEM2_BASE, memory->mem2_size, host_mem2);
   map_bank(table, WII_MEM2_UNC_BASE, memory->mem2_size, host_mem2);
}

bool
wii_recomp_load(wii_cpu *cpu,
                uint32_t address,
                unsigned size,
                bool sign_extend,
                unsigned reg)
{
   uint32_t value = 0;

   if (!cpu || !cpu->memory || reg >= 32 || (size != 1 && size != 2 && size != 4)) {
      return false;
   }
   const uint8_t *ram = wii_mem_ram(cpu->memory, address, size);
   if (ram) {
      value = wii_mem_load_be(ram, size);
   } else {
      const uint32_t chain = cpu->mark.detail;
      wii_profile_enter_detail(&cpu->mark, WII_PROFILE_MEMORY, address);
      const bool ok = wii_cpu_read_memory(cpu, address, size, &value);
      wii_profile_enter_detail(&cpu->mark, WII_PROFILE_NATIVE, chain);
      if (!ok) {
         return false;
      }
   }

   if (sign_extend && size == 1) {
      value = (uint32_t) (int32_t) (int8_t) value;
   } else if (sign_extend && size == 2) {
      value = (uint32_t) (int32_t) (int16_t) value;
   }
   cpu->gpr[reg] = value;
   return true;
}

bool
wii_recomp_store(wii_cpu *cpu,
                 uint32_t address,
                 unsigned size,
                 uint32_t value)
{
   if (!cpu || !cpu->memory || (size != 1 && size != 2 && size != 4)) {
      return false;
   }
   /* The GX pipe is the busiest address that is not RAM: append to it here,
    * without the profiler marks, so the time counts as the block's. */
   if (wii_pipe_write(cpu->memory, address, size, value)) {
      return true;
   }
   uint8_t *ram = wii_mem_ram(cpu->memory, address, size);
   if (ram) {
      wii_mem_store_be(ram, size, value);
      return true;
   }
   const uint32_t chain = cpu->mark.detail;
   wii_profile_enter_detail(&cpu->mark, WII_PROFILE_MEMORY, address);
   const bool ok = wii_cpu_write_memory(cpu, address, size, value);
   wii_profile_enter_detail(&cpu->mark, WII_PROFILE_NATIVE, chain);
   return ok;
}

bool
wii_recomp_fp(wii_cpu *cpu, uint32_t address, unsigned kind, unsigned fr)
{
   if (!cpu) {
      return false;
   }
   /* An FP store to the GX pipe is as short as an integer one: no marks. */
   if ((kind & 4u) != 0 && cpu->memory && wii_pipe_claims(cpu->memory, address)) {
      return wii_cpu_fp_memory(cpu, kind & 6u, fr, address);
   }
   const uint32_t chain = cpu->mark.detail;
   wii_profile_enter_detail(&cpu->mark, WII_PROFILE_MEMORY, address);
   const bool ok = wii_cpu_fp_memory(cpu, kind & 6u, fr, address);
   wii_profile_enter_detail(&cpu->mark, WII_PROFILE_NATIVE, chain);
   return ok;
}

bool
wii_recomp_execute(wii_cpu *cpu, uint32_t pc, uint32_t instruction)
{
   if (!cpu) {
      return false;
   }
   const unsigned opcode = instruction >> 26;
   const unsigned xo = (instruction >> 1) & 0x3FFu;
   if (opcode == 31 && (xo == 54u || xo == 86u) && cpu->halt == WII_HALT_NONE) {
      /* dcbst and dcbf only tell GX about new texels. The SDK flushes whole
       * buffers line by line, so there are no profiler marks here either. */
      const unsigned ra = (instruction >> 16) & 0x1Fu;
      wii_mem_note_write(cpu->memory, (ra ? cpu->gpr[ra] : 0u) +
                                      cpu->gpr[(instruction >> 11) & 0x1Fu], 1);
      cpu->last_instruction = instruction;
      cpu->pc = pc + 4u;
      return true;
   }
   const uint32_t enables = cpu->fpscr & WII_RECOMP_FPSCR_ENABLES;
   const uint32_t chain = cpu->mark.detail;
   wii_profile_enter_detail(&cpu->mark, WII_PROFILE_HELPER, instruction);
   cpu->pc = pc;
   if (wii_cpu_quantized(cpu, instruction)) {
      wii_profile_enter_detail(&cpu->mark, WII_PROFILE_NATIVE, chain);
      return true;
   }
   const wii_halt_reason halt = wii_cpu_execute(cpu, instruction);
   wii_profile_enter_detail(&cpu->mark, WII_PROFILE_NATIVE, chain);
   return halt == WII_HALT_NONE &&
          cpu->pc == pc + 4u &&
          (enables != 0 || (cpu->fpscr & WII_RECOMP_FPSCR_ENABLES) == 0);
}
