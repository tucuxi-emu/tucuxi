/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Broadway's locked cache. From the IBM 750CL user manual: with HID2[LCE]
 * (0x10000000) set, 16 KB of the data cache is scratch memory at
 * 0xE0000000; DMA_U (SPR 922) holds the memory address and the high bits of
 * the line count, DMA_L (SPR 923) the cache address, the low two count bits
 * (bits 2-3), LD (0x10: memory to cache), T (0x02: start) and F (0x01).
 * A count of 0 means 128 lines. The SDK's LCLoadBlocks/LCStoreBlocks and
 * libogc's cache.c program them this way. */
#include "test.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "wii/cpu.h"

#define LC_BASE   0xE0000000u
#define LC_SIZE   0x4000u
#define HID2_LCE  0x10000000u
#define DMA_LD    0x10u
#define DMA_T     0x02u

#define MTSPR_HID2_R3  0x7C78E3A6u /* mtspr 920,r3 */
#define MTSPR_DMAU_R3  0x7C7AE3A6u /* mtspr 922,r3 */
#define MTSPR_DMAL_R4  0x7C9BE3A6u /* mtspr 923,r4 */
#define MFSPR_R5_DMAL  0x7CBBE2A6u /* mfspr r5,923 */
#define DCBZ_L_R6_R3   0x10061FECu /* dcbz_l r6,r3 */

typedef struct
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_cpu cpu;
} lc_fixture;

static lc_fixture *
fixture_new(void)
{
   lc_fixture *f = calloc(1, sizeof(*f));
   WII_CHECK(f != NULL);
   f->mem1 = calloc(1, 0x100000);
   f->mem2 = calloc(1, 0x100000);
   WII_CHECK(f->mem1 != NULL && f->mem2 != NULL);
   WII_CHECK(wii_memory_init(&f->memory, f->mem1, 0x100000, f->mem2, 0x100000));
   wii_cpu_init(&f->cpu, &f->memory, 0x80003100u);
   return f;
}

static void
fixture_free(lc_fixture *f)
{
   free(f->mem1);
   free(f->mem2);
   free(f);
}

static void
run(lc_fixture *f, uint32_t instruction)
{
   WII_CHECK(wii_cpu_execute(&f->cpu, instruction) == WII_HALT_NONE);
}

static void
enable(lc_fixture *f, bool on)
{
   f->cpu.gpr[3] = on ? HID2_LCE : 0u;
   run(f, MTSPR_HID2_R3);
}

/* Start a DMA of @p lines lines between @p memory and @p cache. */
static void
dma(lc_fixture *f, uint32_t memory, uint32_t cache, unsigned lines, bool load)
{
   f->cpu.gpr[3] = memory | ((lines >> 2) & 0x1Fu);
   run(f, MTSPR_DMAU_R3);
   f->cpu.gpr[4] = cache | ((lines & 3u) << 2) | (load ? DMA_LD : 0u) | DMA_T;
   run(f, MTSPR_DMAL_R4);
}

WII_TEST(locked_cache_is_mapped_while_hid2_lce_is_set)
{
   lc_fixture *f = fixture_new();
   uint32_t value = 0;

   WII_CHECK(!wii_mem_write(&f->memory, LC_BASE, 4, 1u));

   enable(f, true);
   WII_CHECK(wii_mem_write(&f->memory, LC_BASE + 0x20u, 4, 0x12345678u));
   WII_CHECK(wii_mem_read(&f->memory, LC_BASE + 0x20u, 4, &value));
   WII_CHECK_U32(value, 0x12345678u);
   WII_CHECK(wii_mem_write(&f->memory, LC_BASE + LC_SIZE - 4u, 4, 7u));
   WII_CHECK(!wii_mem_write(&f->memory, LC_BASE + LC_SIZE, 4, 7u));

   /* dcbz_l clears a whole line of it, as LCEnable does. */
   f->cpu.gpr[6] = 0;
   f->cpu.gpr[3] = LC_BASE + 0x3Cu;
   run(f, DCBZ_L_R6_R3);
   WII_CHECK(wii_mem_read(&f->memory, LC_BASE + 0x20u, 4, &value));
   WII_CHECK_U32(value, 0u);

   enable(f, false);
   WII_CHECK(!wii_mem_read(&f->memory, LC_BASE, 4, &value));

   fixture_free(f);
}

WII_TEST(locked_cache_dma_loads_and_stores_lines)
{
   lc_fixture *f = fixture_new();
   uint32_t value = 0;
   enable(f, true);

   for (uint32_t i = 0; i < 0x80u; i += 4) {
      WII_CHECK(wii_mem_write(&f->memory, 0x80010000u + i, 4, 0xA0000000u + i));
   }
   /* Two lines, memory to cache; T reads back clear once it is done. */
   dma(f, 0x80010000u, LC_BASE + 0x100u, 2, true);
   WII_CHECK(wii_mem_read(&f->memory, LC_BASE + 0x100u, 4, &value));
   WII_CHECK_U32(value, 0xA0000000u);
   WII_CHECK(wii_mem_read(&f->memory, LC_BASE + 0x13Cu, 4, &value));
   WII_CHECK_U32(value, 0xA000003Cu);
   WII_CHECK(wii_mem_read(&f->memory, LC_BASE + 0x140u, 4, &value));
   WII_CHECK_U32(value, 0u);
   run(f, MFSPR_R5_DMAL);
   WII_CHECK_U32(f->cpu.gpr[5] & DMA_T, 0u);

   /* Five lines (high count bits in DMA_U), cache to memory. */
   for (uint32_t i = 0; i < 0xA0u; i += 4) {
      WII_CHECK(wii_mem_write(&f->memory, LC_BASE + 0x1000u + i, 4, 0xB0000000u + i));
   }
   dma(f, 0x80020000u, LC_BASE + 0x1000u, 5, false);
   WII_CHECK(wii_mem_read(&f->memory, 0x8002009Cu, 4, &value));
   WII_CHECK_U32(value, 0xB000009Cu);
   WII_CHECK(wii_mem_read(&f->memory, 0x800200A0u, 4, &value));
   WII_CHECK_U32(value, 0u);

   /* A count of 0 moves 128 lines (4 KB). */
   WII_CHECK(wii_mem_write(&f->memory, LC_BASE + 0x2FFCu, 4, 0xC0FFEEu));
   dma(f, 0x80030000u, LC_BASE + 0x2000u, 0, false);
   WII_CHECK(wii_mem_read(&f->memory, 0x80030FFCu, 4, &value));
   WII_CHECK_U32(value, 0xC0FFEEu);

   fixture_free(f);
}

/* A DMA marks the pages it writes, so GX sees new texels, and one that runs
 * off the end of memory moves the lines that fit. */
WII_TEST(locked_cache_dma_marks_pages_and_stops_at_the_end)
{
   lc_fixture *f = fixture_new();
   uint32_t value = 0;
   enable(f, true);
   for (uint32_t i = 0; i < 0x80u; i += 4) {
      WII_CHECK(wii_mem_write(&f->memory, LC_BASE + i, 4, 0xD0000000u + i));
   }

   uint32_t epoch = wii_mem_next_epoch(&f->memory);
   dma(f, 0x80010FE0u, LC_BASE, 2, false);
   WII_CHECK(wii_mem_written_since(&f->memory, 0x80010FE0u, 32u, epoch));
   WII_CHECK(wii_mem_written_since(&f->memory, 0x80011000u, 32u, epoch));
   WII_CHECK(!wii_mem_written_since(&f->memory, 0x80012000u, 32u, epoch));

   dma(f, 0x800FFFC0u, LC_BASE, 4, false);
   WII_CHECK(wii_mem_read(&f->memory, 0x800FFFFCu, 4, &value));
   WII_CHECK_U32(value, 0xD000003Cu);
   run(f, MFSPR_R5_DMAL);
   WII_CHECK_U32(f->cpu.gpr[5] & DMA_T, 0u);

   fixture_free(f);
}
