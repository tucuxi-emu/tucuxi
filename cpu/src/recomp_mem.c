/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/recomp_mem.h"

bool
wii_recomp_load(wii_cpu *cpu,
                uint32_t address,
                unsigned size,
                bool sign_extend,
                unsigned reg)
{
   uint32_t value = 0;

   if (!cpu || reg >= 32 || (size != 1 && size != 2 && size != 4)) {
      return false;
   }
   if (!wii_cpu_read_memory(cpu, address, size, &value)) {
      return false;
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
   if (!cpu || (size != 1 && size != 2 && size != 4)) {
      return false;
   }
   return wii_cpu_write_memory(cpu, address, size, value);
}

bool
wii_recomp_fp(wii_cpu *cpu, uint32_t address, unsigned kind, unsigned fr)
{
   return wii_cpu_fp_memory(cpu, kind & 6u, fr, address);
}

bool
wii_recomp_execute(wii_cpu *cpu, uint32_t pc, uint32_t instruction)
{
   if (!cpu) {
      return false;
   }
   cpu->pc = pc;
   return wii_cpu_execute(cpu, instruction) == WII_HALT_NONE &&
          cpu->pc == pc + 4u;
}
