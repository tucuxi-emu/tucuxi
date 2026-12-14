/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/dsp.h"

#include <string.h>

static uint16_t
read_register(const wii_dsp *dsp, unsigned index)
{
   uint16_t value = dsp->regs[index];
   if (index == 5) { /* DSPCSR */
      value &= (uint16_t) ~WII_DSP_CSR_RESET;
      value |= WII_DSP_CSR_ARINT;
   }

   return value;
}

static void
write_register(wii_dsp *dsp, unsigned index, uint16_t value)
{
   if (index == 5) {
      dsp->regs[index] = value & (uint16_t) ~WII_DSP_CSR_RESET;
      if (value & 0x0004u) {
         dsp->halt_seen = true;
         dsp->regs[2] &= (uint16_t) ~0x8000u;
      } else if (dsp->halt_seen && (value & WII_DSP_CSR_RESET) == 0) {
         /* HALT cleared outside a reset: DSP reports ready. */
         dsp->regs[2] |= 0x8000u;
      }
   } else {
      dsp->regs[index] = value;
   }
}

void
wii_dsp_init(wii_dsp *dsp)
{
   if (dsp) {
      memset(dsp, 0, sizeof(*dsp));
   }
}

bool
wii_dsp_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value)
{
   wii_dsp *dsp = ctx;
   uint32_t offset;

   if (!dsp || !value ||
       address < WII_DSP_BASE ||
       address + size > WII_DSP_BASE + WII_DSP_SIZE ||
       (size != 2 && size != 4)) {
      return false;
   }

   offset = address - WII_DSP_BASE;
   if ((offset & 1u) != 0) {
      return false;
   }

   const unsigned index = offset / 2u;

   if (size == 2) {
      if (write) {
         write_register(dsp, index, (uint16_t) *value);
      } else {
         *value = read_register(dsp, index);
      }
      return true;
   }

   if (index + 1 >= WII_DSP_SIZE / 2) {
      return false;
   }

   if (write) {
      write_register(dsp, index, (uint16_t) (*value >> 16));
      write_register(dsp, index + 1u, (uint16_t) *value);
   } else {
      *value = ((uint32_t) read_register(dsp, index) << 16) |
               read_register(dsp, index + 1u);
   }
   return true;
}
