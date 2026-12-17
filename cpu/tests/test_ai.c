/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Audio interface placeholder. Register layout from YAGCD and WiiBrew
 * ("Hardware/Audio Interface"), not from ai.c: AICR at 0xCD006C00 (PSTAT
 * 0x01, AISFR 0x02: 48 kHz when set, SCRESET 0x20), AIVR +4, AISCNT +8,
 * AIIT +0xC. The timebase runs at 60.75 MHz. */
#include "test.h"

#include "wii/ai.h"
#include "wii/ios.h"

#include <stdlib.h>

#define AICR   0xCD006C00u
#define AIVR   0xCD006C04u
#define AISCNT 0xCD006C08u
#define AIIT   0xCD006C0Cu
#define PSTAT   0x01u
#define AISFR   0x02u
#define SCRESET 0x20u
#define TB_PER_SECOND 60750000ull

static uint32_t
ai_read(wii_ai *ai, uint32_t address)
{
   uint32_t value = 0xDEADBEEFu;
   WII_CHECK(wii_ai_mmio(ai, address, 4, false, &value));
   return value;
}

static void
ai_write(wii_ai *ai, uint32_t address, uint32_t value)
{
   WII_CHECK(wii_ai_mmio(ai, address, 4, true, &value));
}

/* What the SDK's AI init does: reset the counter, pick the rate, start
 * playback, then wait for the counter to move. */
WII_TEST(ai_sample_counter_runs_while_playing)
{
   uint64_t tb = 1000;
   wii_ai ai;
   wii_ai_init(&ai, &tb);

   ai_write(&ai, AICR, SCRESET | AISFR | PSTAT);
   WII_CHECK_U32(ai_read(&ai, AISCNT), 0u);
   WII_CHECK_U32(ai_read(&ai, AICR) & SCRESET, 0u);
   WII_CHECK_U32(ai_read(&ai, AICR) & (AISFR | PSTAT), AISFR | PSTAT);

   tb += TB_PER_SECOND / 100u; /* 10 ms at 48 kHz */
   WII_CHECK_U32(ai_read(&ai, AISCNT), 480u);

   /* Stopped, it holds its value; playing again, it continues. */
   ai_write(&ai, AICR, AISFR);
   tb += TB_PER_SECOND;
   WII_CHECK_U32(ai_read(&ai, AISCNT), 480u);
   ai_write(&ai, AICR, PSTAT); /* 32 kHz */
   tb += TB_PER_SECOND / 100u;
   WII_CHECK_U32(ai_read(&ai, AISCNT), 800u);

   /* SCRESET zeroes it. */
   ai_write(&ai, AICR, SCRESET | PSTAT);
   WII_CHECK_U32(ai_read(&ai, AISCNT), 0u);
}

WII_TEST(ai_registers_hold_values_and_are_routed_by_ios)
{
   uint64_t tb = 0;
   wii_ai ai;
   wii_ai_init(&ai, &tb);
   ai_write(&ai, AIVR, 0x0000FFFFu);
   WII_CHECK_U32(ai_read(&ai, AIVR), 0x0000FFFFu);
   ai_write(&ai, AIIT, 0x1234u);
   WII_CHECK_U32(ai_read(&ai, AIIT), 0x1234u);

   uint8_t *mem1 = calloc(1, 0x100000);
   uint8_t *mem2 = calloc(1, 0x100000);
   wii_memory memory;
   wii_ios ios;
   WII_CHECK(mem1 != NULL && mem2 != NULL);
   WII_CHECK(wii_memory_init(&memory, mem1, 0x100000, mem2, 0x100000));
   WII_CHECK(wii_ios_init(&ios, &memory));
   wii_ios_attach_ai(&ios, &ai);
   WII_CHECK(wii_mem_write(&memory, AICR, 4, SCRESET | AISFR | PSTAT));
   tb += TB_PER_SECOND / 1000u;
   uint32_t count = 0;
   WII_CHECK(wii_mem_read(&memory, AISCNT, 4, &count));
   WII_CHECK_U32(count, 48u);
   free(mem1);
   free(mem2);
}
