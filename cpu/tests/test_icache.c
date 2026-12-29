/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Broadway instruction cache. Geometry and HID0 bits from the IBM 750CL
 * user manual: 32 KB, 8 ways x 128 sets of 32-byte lines, physically
 * tagged, pseudo-LRU replacement; HID0 ICE = 0x8000, ICFI = 0x0800 (clears
 * itself). Encodings are written from the architecture. */
#include "test.h"

#include <stdlib.h>

#include "wii/cpu.h"
#include "wii/recomp.h"

#define CODE      0x80003200u
#define LI_R4(v)  (0x38800000u | (uint16_t) (v)) /* addi r4,0,v */
#define MTSPR_HID0_R3 0x7C70FBA6u                /* mtspr 1008,r3 */
#define MFSPR_R6_HID0 0x7CD0FAA6u                /* mfspr r6,1008 */
#define ICBI_R5   0x7C002FACu                    /* icbi 0,r5 */
#define HID0_ICE  0x8000u
#define HID0_ICFI 0x0800u
#define SET_STRIDE 0x1000u /* 128 sets x 32 bytes */

typedef struct
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_cpu cpu;
} icache_fixture;

static icache_fixture *
fixture_new(uint32_t hid0)
{
   icache_fixture *f = calloc(1, sizeof(*f));
   WII_CHECK(f != NULL);
   f->mem1 = calloc(1, 0x100000);
   f->mem2 = calloc(1, 0x100000);
   WII_CHECK(f->mem1 != NULL && f->mem2 != NULL);
   WII_CHECK(wii_memory_init(&f->memory, f->mem1, 0x100000, f->mem2, 0x100000));
   wii_cpu_init(&f->cpu, &f->memory, CODE);
   f->cpu.gpr[3] = hid0;
   WII_CHECK(wii_cpu_execute(&f->cpu, MTSPR_HID0_R3) == WII_HALT_NONE);
   return f;
}

static void
fixture_free(icache_fixture *f)
{
   free(f->mem1);
   free(f->mem2);
   free(f);
}

/* Run the single instruction at @p pc and return what it left in r4. */
static uint32_t
run_at(icache_fixture *f, uint32_t pc)
{
   f->cpu.pc = pc;
   f->cpu.gpr[4] = 0xFFFFFFFFu;
   WII_CHECK(wii_cpu_step(&f->cpu) == WII_HALT_NONE);
   return f->cpu.gpr[4];
}

static void
put(icache_fixture *f, uint32_t address, uint32_t word)
{
   WII_CHECK(wii_mem_write(&f->memory, address, 4, word));
}

WII_TEST(icache_keeps_old_code_until_icbi)
{
   icache_fixture *f = fixture_new(HID0_ICE);

   put(f, CODE, LI_R4(1));
   WII_CHECK_U32(run_at(f, CODE), 1u);

   /* A store does not reach the instruction cache. */
   put(f, CODE, LI_R4(2));
   WII_CHECK_U32(run_at(f, CODE), 1u);
   /* The cache is physically tagged: the real-mode address hits the line. */
   WII_CHECK_U32(run_at(f, CODE & 0x0FFFFFFFu), 1u);

   /* icbi on any address in the line drops it. */
   f->cpu.gpr[5] = CODE + 0x1Cu;
   WII_CHECK(wii_cpu_execute(&f->cpu, ICBI_R5) == WII_HALT_NONE);
   WII_CHECK_U32(run_at(f, CODE), 2u);

   fixture_free(f);
}

WII_TEST(icache_flash_invalidate_drops_every_line_and_clears_itself)
{
   icache_fixture *f = fixture_new(HID0_ICE);

   put(f, CODE, LI_R4(1));
   put(f, CODE + 0x4000u, LI_R4(3));
   WII_CHECK_U32(run_at(f, CODE), 1u);
   WII_CHECK_U32(run_at(f, CODE + 0x4000u), 3u);
   put(f, CODE, LI_R4(2));
   put(f, CODE + 0x4000u, LI_R4(4));

   f->cpu.gpr[3] = HID0_ICE | HID0_ICFI;
   WII_CHECK(wii_cpu_execute(&f->cpu, MTSPR_HID0_R3) == WII_HALT_NONE);
   WII_CHECK(wii_cpu_execute(&f->cpu, MFSPR_R6_HID0) == WII_HALT_NONE);
   WII_CHECK_U32(f->cpu.gpr[6], HID0_ICE);
   WII_CHECK_U32(run_at(f, CODE), 2u);
   WII_CHECK_U32(run_at(f, CODE + 0x4000u), 4u);

   fixture_free(f);
}

WII_TEST(icache_disabled_or_uncached_fetches_read_memory)
{
   icache_fixture *f = fixture_new(0);

   put(f, CODE, LI_R4(1));
   WII_CHECK_U32(run_at(f, CODE), 1u);
   put(f, CODE, LI_R4(2));
   WII_CHECK_U32(run_at(f, CODE), 2u);

   /* With the cache on, the uncached mirror still reads memory. */
   f->cpu.gpr[3] = HID0_ICE;
   WII_CHECK(wii_cpu_execute(&f->cpu, MTSPR_HID0_R3) == WII_HALT_NONE);
   const uint32_t uncached = (CODE & 0x0FFFFFFFu) | 0xC0000000u;
   WII_CHECK_U32(run_at(f, uncached), 2u);
   put(f, CODE, LI_R4(3));
   WII_CHECK_U32(run_at(f, uncached), 3u);

   fixture_free(f);
}

/* Nine lines that share a set: the ninth replaces the least recently used
 * of the eight ways, here the first line, and the others stay. */
WII_TEST(icache_ninth_line_in_a_set_evicts_the_oldest)
{
   icache_fixture *f = fixture_new(HID0_ICE);

   for (uint32_t i = 0; i < 9u; i++) {
      put(f, CODE + i * SET_STRIDE, LI_R4(i));
   }
   for (uint32_t i = 0; i < 8u; i++) {
      WII_CHECK_U32(run_at(f, CODE + i * SET_STRIDE), i);
   }
   for (uint32_t i = 0; i < 9u; i++) {
      put(f, CODE + i * SET_STRIDE, LI_R4(0x100u + i));
   }
   WII_CHECK_U32(run_at(f, CODE + 8u * SET_STRIDE), 0x108u);
   WII_CHECK_U32(run_at(f, CODE), 0x100u);
   WII_CHECK_U32(run_at(f, CODE + 1u * SET_STRIDE), 1u);
   WII_CHECK_U32(run_at(f, CODE + 7u * SET_STRIDE), 7u);

   fixture_free(f);
}

/* A loader's last loop clears all of memory, itself included, and goes on
 * running from the cache. */
WII_TEST(recompiler_reads_code_the_cache_still_holds)
{
   icache_fixture *f = fixture_new(HID0_ICE);
   wii_recomp_block block;

   put(f, CODE, LI_R4(1));
   put(f, CODE + 4u, 0x4E800020u); /* blr */
   put(f, CODE + 8u, LI_R4(2));
   put(f, CODE + 12u, 0x4E800020u);
   put(f, CODE + 32u, LI_R4(3));
   put(f, CODE + 36u, 0x4E800020u);
   WII_CHECK(wii_recomp_discover_cached(&f->cpu, CODE, &block));
   WII_CHECK_U32(block.count, 2);
   for (uint32_t at = 0; at < 64u; at += 4u) {
      put(f, CODE + at, 0);
   }
   /* The rest of the line that ran is cached; the next line never was. */
   WII_CHECK(wii_recomp_discover_cached(&f->cpu, CODE + 8u, &block));
   WII_CHECK_U32(block.words[0], LI_R4(2));
   WII_CHECK(!wii_recomp_discover_cached(&f->cpu, CODE + 32u, &block));
   WII_CHECK(!wii_recomp_discover_cached(NULL, CODE, &block));
   fixture_free(f);
}

WII_TEST(code_map_reports_only_invalidated_lines_with_blocks)
{
   icache_fixture *f = fixture_new(HID0_ICE);
   wii_code_map *map = calloc(1, sizeof(*map));
   WII_CHECK(map != NULL);
   f->cpu.code_map = map;

   put(f, CODE, LI_R4(1));
   const uint32_t before = wii_recomp_code_hash(&f->cpu, CODE, 4);
   wii_code_map_add(map, CODE, 9); /* this line and the next */
   f->cpu.gpr[5] = CODE - 4u;
   WII_CHECK(wii_cpu_execute(&f->cpu, ICBI_R5) == WII_HALT_NONE);
   f->cpu.gpr[5] = CODE + 64u;
   WII_CHECK(wii_cpu_execute(&f->cpu, ICBI_R5) == WII_HALT_NONE);
   WII_CHECK(!map->stale);

   /* The real-mode address names the same line. */
   f->cpu.gpr[5] = (CODE + 0x24u) & 0x0FFFFFFFu;
   WII_CHECK(wii_cpu_execute(&f->cpu, ICBI_R5) == WII_HALT_NONE);
   WII_CHECK(map->stale);
   WII_CHECK(wii_code_map_is_stale(map, CODE, 9));
   WII_CHECK(!wii_code_map_is_stale(map, CODE, 8));
   WII_CHECK(wii_code_map_is_stale(map, CODE + 0x20u, 1));
   WII_CHECK(!wii_code_map_is_stale(map, CODE + 0x40u, 1));

   WII_CHECK_U32(wii_recomp_code_hash(&f->cpu, CODE, 4), before);
   put(f, CODE + 12u, LI_R4(9));
   WII_CHECK(wii_recomp_code_hash(&f->cpu, CODE, 4) != before);

   /* MEM2, and a flash invalidate. */
   wii_code_map_clear(map);
   wii_code_map_add(map, 0x90000000u, 1);
   wii_code_map_invalidate(map, 0x90000010u);
   WII_CHECK(map->stale && !wii_code_map_is_stale(map, CODE, 1));
   wii_code_map_clear(map);
   f->cpu.gpr[3] = HID0_ICE | HID0_ICFI;
   WII_CHECK(wii_cpu_execute(&f->cpu, MTSPR_HID0_R3) == WII_HALT_NONE);
   WII_CHECK(wii_code_map_is_stale(map, CODE, 1));
   free(map);
   fixture_free(f);
}
