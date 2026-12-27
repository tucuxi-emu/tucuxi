/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Places blocks in a fixed region of memory (the renderer's textures).
 *
 * The arena only does arithmetic on offsets; the caller owns the memory. It
 * keeps the blocks in use, in address order, and a new block goes in the
 * first gap that holds all of it. Gaps are what lies between blocks, so
 * freed neighbours join by themselves and a block can never overlap another.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/** Blocks an arena can hold. */
#define GX_ARENA_BLOCKS 224u

/** Returned by gx_arena_reserve() when nothing fits. */
#define GX_ARENA_NONE UINT32_MAX

typedef struct gx_arena_block {
   uint32_t offset;
   uint32_t size;
} gx_arena_block;

typedef struct gx_arena {
   uint32_t size;                          /**< Bytes in the region. */
   uint32_t count;                         /**< Blocks in use. */
   gx_arena_block blocks[GX_ARENA_BLOCKS]; /**< In address order. */
} gx_arena;

/** Start with an empty region of `size` bytes. */
void
gx_arena_init(gx_arena *arena, uint32_t size);

/**
 * Reserve `size` bytes at a multiple of `alignment` (any non-zero value).
 * @return The block's offset, or #GX_ARENA_NONE if no gap holds it.
 */
uint32_t
gx_arena_reserve(gx_arena *arena, uint32_t size, uint32_t alignment);

/** Free the block that starts at `offset`; false if there is none. */
bool
gx_arena_release(gx_arena *arena, uint32_t offset);
