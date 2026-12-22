/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "gx/arena.h"

#include <string.h>

void
gx_arena_init(gx_arena *arena, uint32_t size)
{
   memset(arena, 0, sizeof(*arena));
   arena->size = size;
}

uint32_t
gx_arena_reserve(gx_arena *arena, uint32_t size, uint32_t alignment)
{
   if (size == 0 || alignment == 0 || arena->count == GX_ARENA_BLOCKS) {
      return GX_ARENA_NONE;
   }
   uint64_t gap = 0;
   for (uint32_t i = 0; i <= arena->count; i++) {
      const uint64_t start = (gap + alignment - 1u) / alignment * alignment;
      const uint32_t end = i < arena->count ? arena->blocks[i].offset : arena->size;
      if (start + size <= end) {
         memmove(&arena->blocks[i + 1u], &arena->blocks[i],
                 (arena->count - i) * sizeof(arena->blocks[0]));
         arena->blocks[i] = (gx_arena_block) { (uint32_t) start, size };
         arena->count++;
         return (uint32_t) start;
      }
      if (i < arena->count) {
         gap = (uint64_t) arena->blocks[i].offset + arena->blocks[i].size;
      }
   }
   return GX_ARENA_NONE;
}

bool
gx_arena_release(gx_arena *arena, uint32_t offset)
{
   for (uint32_t i = 0; i < arena->count; i++) {
      if (arena->blocks[i].offset == offset) {
         arena->count--;
         memmove(&arena->blocks[i], &arena->blocks[i + 1u],
                 (arena->count - i) * sizeof(arena->blocks[0]));
         return true;
      }
   }
   return false;
}
