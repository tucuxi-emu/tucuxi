/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/ai.h"

#include <string.h>

#define AICR_PSTAT   0x01u
#define AICR_AISFR   0x02u
#define AICR_SCRESET 0x20u
#define TB_HZ 60750000ull

static uint64_t
now(const wii_ai *ai)
{
   return ai->tb ? *ai->tb : 0u;
}

static uint32_t
sample_count(const wii_ai *ai)
{
   if (!(ai->control & AICR_PSTAT)) {
      return ai->count_base;
   }
   const uint64_t rate = (ai->control & AICR_AISFR) ? 48000u : 32000u;
   const uint64_t elapsed = now(ai) - ai->start_tb;
   return ai->count_base + (uint32_t) (elapsed * rate / TB_HZ);
}

static void
write_control(wii_ai *ai, uint32_t value)
{
   /* Bank the samples counted so far at the old rate and state. */
   ai->count_base = sample_count(ai);
   ai->start_tb = now(ai);
   if (value & AICR_SCRESET) {
      ai->count_base = 0;
   }
   ai->control = value & ~AICR_SCRESET;
}

void
wii_ai_init(wii_ai *ai, const uint64_t *tb)
{
   if (ai) {
      memset(ai, 0, sizeof(*ai));
      ai->tb = tb;
   }
}

bool
wii_ai_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value)
{
   wii_ai *ai = ctx;

   if (!ai || !value || size != 4 || address < WII_AI_BASE ||
       address >= WII_AI_BASE + WII_AI_SIZE || (address & 3u) != 0) {
      return false;
   }
   switch (address - WII_AI_BASE) {
   case 0x0:
      if (write) {
         write_control(ai, *value);
      } else {
         *value = ai->control;
      }
      return true;
   case 0x4:
      if (write) {
         ai->volume = *value;
      } else {
         *value = ai->volume;
      }
      return true;
   case 0x8:
      if (!write) {
         *value = sample_count(ai);
      }
      return true;
   default:
      if (write) {
         ai->interrupt_timing = *value;
      } else {
         *value = ai->interrupt_timing;
      }
      return true;
   }
}
