/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Textures the guest makes by copying the EFB (GX_CopyTex).
 *
 * On a Wii such a copy writes texels to guest memory. Here only the renderer
 * has the pixels, so it keeps the copy as a texture of its own, and a draw
 * that samples that address uses it instead of decoding guest memory. The
 * thread that owns the guest keeps the list, in the texture cache, and
 * assigns the slots; the renderer follows it.
 *
 * Guest memory is not written, which is also how a stale copy is noticed: if
 * the texels there have changed since, the guest has put another image at
 * the address, and the copy is dropped.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gx/draw.h"
#include "gx/texture_cache.h"

/** EFB pixel formats (GX_PF_*) that matter to a copy. */
enum { GX_EFB_RGBA6 = 1, GX_EFB_Z24 = 3 };

/** The texture a copy makes. */
typedef struct gx_efb_image
{
   uint16_t width;
   uint16_t height;
   uint8_t format; /**< GX_TF_*, as the program samples it. */
} gx_efb_image;

/**
 * Whether the renderer can make a texture of a copy: a known format, from a
 * place in the EFB. It may reach past the edge, where the last pixels repeat.
 */
bool
gx_efb_copy_supported(const gx_efb_copy *copy);

/** Whether a copy takes the depth buffer instead of the colours. */
bool
gx_efb_copy_is_depth(const gx_efb_copy *copy);

/**
 * Whether a copy changes the pixels, or reaches past the EFB, and so needs a
 * shader (gx/copy_glsl.h). One that does not is a plain copy of a rectangle;
 * the bits RGB565 and RGB5A3 would lose are kept.
 */
bool
gx_efb_copy_converts(const gx_efb_copy *copy);

/** The size and format of the texture that a supported copy makes. */
void
gx_efb_copy_image(const gx_efb_copy *copy, gx_efb_image *out);

/**
 * Give each of a frame's copies to a texture a slot. An image the cache holds
 * from the same address is dropped.
 *
 * @param cache   Holds the list.
 * @param frame   The frame with the copies.
 * @param builder Its builder, for guest memory.
 * @param[out] slots The slot of each copy, or 0xFF for copies to the XFB and
 *                   those that are not supported.
 */
void
gx_efb_textures_take(gx_texture_cache *cache, const gx_frame *frame,
                     const gx_frame_builder *builder, uint8_t slots[GX_FRAME_MAX_COPIES]);

/**
 * Look for the copy that a texture map samples.
 *
 * @return true with its slot in @p slot, or false when guest memory is to be
 *         decoded.
 */
bool
gx_efb_textures_find(gx_texture_cache *cache, const gx_texture_map *map,
                     const gx_frame_builder *builder, uint32_t *slot);
