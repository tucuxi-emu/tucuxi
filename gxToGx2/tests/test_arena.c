/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Where the renderer's textures go in memory. */
#include "test.h"

#include "gx/arena.h"

GX_TEST(arena_reuses_a_gap_only_for_what_fits_in_it)
{
   gx_arena arena;
   gx_arena_init(&arena, 1000);
   GX_CHECK(gx_arena_reserve(&arena, 100, 1) == 0);
   GX_CHECK(gx_arena_reserve(&arena, 300, 1) == 100);
   GX_CHECK(gx_arena_release(&arena, 0));
   /* Too big for the gap at 0: behind the block still in use, not over it. */
   GX_CHECK(gx_arena_reserve(&arena, 200, 1) == 400);
   GX_CHECK(gx_arena_reserve(&arena, 60, 1) == 0);
   GX_CHECK(gx_arena_reserve(&arena, 40, 1) == 60);
}

GX_TEST(arena_joins_neighbouring_gaps)
{
   gx_arena arena;
   gx_arena_init(&arena, 300);
   GX_CHECK(gx_arena_reserve(&arena, 100, 1) == 0);
   GX_CHECK(gx_arena_reserve(&arena, 100, 1) == 100);
   GX_CHECK(gx_arena_reserve(&arena, 100, 1) == 200);
   GX_CHECK(gx_arena_reserve(&arena, 1, 1) == GX_ARENA_NONE);
   GX_CHECK(gx_arena_release(&arena, 100));
   GX_CHECK(gx_arena_release(&arena, 0));
   GX_CHECK(gx_arena_reserve(&arena, 200, 1) == 0);
}

GX_TEST(arena_aligns_and_rejects_what_does_not_fit)
{
   gx_arena arena;
   gx_arena_init(&arena, 0x4000);
   GX_CHECK(gx_arena_reserve(&arena, 0x10, 0x2000) == 0);
   GX_CHECK(gx_arena_reserve(&arena, 0x2001, 0x2000) == GX_ARENA_NONE);
   GX_CHECK(gx_arena_reserve(&arena, 0x2000, 0x2000) == 0x2000);
   GX_CHECK(gx_arena_reserve(&arena, 0, 1) == GX_ARENA_NONE);
   GX_CHECK(gx_arena_reserve(&arena, 1, 0) == GX_ARENA_NONE);
   GX_CHECK(gx_arena_reserve(&arena, UINT32_MAX, 1) == GX_ARENA_NONE);
   GX_CHECK(!gx_arena_release(&arena, 0x1000));
   GX_CHECK(gx_arena_release(&arena, 0x2000));
}

GX_TEST(arena_never_overlaps_blocks)
{
   gx_arena arena;
   uint32_t random = 12345;
   unsigned overlaps = 0;
   unsigned placed = 0;
   gx_arena_init(&arena, 100000);
   for (unsigned step = 0; step < 20000; step++) {
      random = random * 1103515245u + 12345u;
      const uint32_t pick = random >> 8;
      if (arena.count && pick % 3u == 0) {
         GX_CHECK(gx_arena_release(&arena, arena.blocks[pick / 3u % arena.count].offset));
      } else if (gx_arena_reserve(&arena, 1u + pick % 5000u, 1u << (pick % 9u)) != GX_ARENA_NONE) {
         placed++;
      }
      uint32_t end = 0;
      for (uint32_t i = 0; i < arena.count; i++) {
         overlaps += arena.blocks[i].offset < end;
         end = arena.blocks[i].offset + arena.blocks[i].size;
      }
      overlaps += end > arena.size;
   }
   GX_CHECK(overlaps == 0);
   GX_CHECK(placed > 1000);
}

GX_TEST(arena_holds_a_limited_number_of_blocks)
{
   gx_arena arena;
   gx_arena_init(&arena, 1000);
   for (uint32_t i = 0; i < GX_ARENA_BLOCKS; i++) {
      GX_CHECK(gx_arena_reserve(&arena, 1, 1) == i);
   }
   GX_CHECK(gx_arena_reserve(&arena, 1, 1) == GX_ARENA_NONE);
   GX_CHECK(gx_arena_release(&arena, 5));
   GX_CHECK(gx_arena_reserve(&arena, 1, 1) == 5);
}
