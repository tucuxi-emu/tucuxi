/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief The palettes a frame's draws saw.
 *
 * A program may load many palettes into the same place in TMEM, one after
 * another, and draw with each. A frame's textures are only decoded once it is
 * complete (gx/frame_textures.h), when TMEM holds the last one. So the frame
 * builder keeps a copy of the palette each draw saw, and names it in the
 * draw's texture maps (gx_texture_map.palette). The name is a digest of the
 * colours: the same palette loaded again, or elsewhere, has the same name, and
 * an image the renderer holds is found by it.
 *
 * There are two halves. When one is full the other is emptied and filled, so a
 * palette stays for at least #GX_PALETTES_HALF bytes of others, or
 * #GX_PALETTES_PER_HALF of them, after the last draw that saw it.
 */

#pragma once

#include <stdint.h>

#include "gx/texture.h"

/** Bytes of palettes in each half. A C8 palette has 512, the largest 32 KiB. */
#define GX_PALETTES_HALF 0x20000u
/** Palettes in each half. */
#define GX_PALETTES_PER_HALF 256u

/** Kept palettes. */
typedef struct gx_palettes
{
   struct
   {
      uint32_t count;
      uint32_t used;                            /**< Bytes in use. */
      uint32_t names[GX_PALETTES_PER_HALF];
      uint32_t offsets[GX_PALETTES_PER_HALF];
      uint32_t sizes[GX_PALETTES_PER_HALF];
      uint8_t bytes[GX_PALETTES_HALF];
   } half[2];
   unsigned current; /**< The half being filled. */
} gx_palettes;

/** Forget all palettes. */
void
gx_palettes_reset(gx_palettes *palettes);

/** Bytes of palette an image of a format can read; 0 for one without. */
uint32_t
gx_palette_size(unsigned format);

/**
 * Keep a palette, unless it is there already.
 *
 * @param palettes Where to keep it.
 * @param entries  Its colours, as in TMEM.
 * @param size     Bytes: a multiple of 32, at most #GX_PALETTES_HALF.
 *
 * @return Its name; 0 for NULL arguments or a bad size.
 */
uint32_t
gx_palettes_keep(gx_palettes *palettes, const uint8_t *entries, uint32_t size);

/**
 * Find a palette by its name.
 *
 * @param palettes Where it was kept.
 * @param name     From gx_palettes_keep().
 * @param size     The size it was kept with.
 *
 * @return Its colours, or NULL if it is not there any more.
 */
const uint8_t *
gx_palettes_find(const gx_palettes *palettes, uint32_t name, uint32_t size);
