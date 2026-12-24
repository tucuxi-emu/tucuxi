/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief The identity of a GX texture image, and the mip levels it can have.
 *
 * A texture map names an image (address, size, format and, for the
 * colour-indexed formats, the palette) and a sampler (wrap, filter, LOD
 * range). Two maps with the same image and different samplers share one
 * decoded, uploaded image, so the cache key is the image alone:
 * gx_texture_image_of() gives it, and gx_texture_image_of_equal() compares
 * two.
 *
 * An image needs a mip pyramid when its LOD range can reach past level 0
 * (gx_texture_image_lods()); the renderer uploads only level 0 for now. Each
 * level halves both sides, rounded
 * down but never below one texel, down to 1x1; an image whose sides are not
 * powers of two has its last levels 1 texel wide or tall.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gx/bp_state.h"
#include "gx/texture.h"

/**
 * Largest mip chain a GX image can have: 1024x1024 halves to 1x1 in 11
 * levels.
 */
#define GX_TEXTURE_MAX_LEVELS 11u

/** What identifies a texture image: everything but the sampler. */
typedef struct gx_texture_image_key
{
   uint32_t address;     /**< Physical guest address of level 0. */
   uint16_t width;       /**< Level 0 width in texels. */
   uint16_t height;      /**< Level 0 height in texels. */
   uint8_t format;       /**< #gx_texture_format. */
   uint8_t tlut_format;  /**< #gx_tlut_format; unused without a TLUT. */
   uint32_t tlut_offset; /**< TLUT byte offset in TMEM; unused without a TLUT. */
} gx_texture_image_key;

/**
 * The key of an image, as a hashable value.
 *
 * The palette fields are zeroed for formats that read no TLUT, so two maps
 * of a direct-colour image always share a key.
 *
 * @param map   Texture map (its image fields are read).
 * @param[out] out Receives the key.
 *
 * @return false for NULL arguments.
 */
bool
gx_texture_image_of(const gx_texture_map *map, gx_texture_image_key *out);

/** Whether two keys name the same image. */
bool
gx_texture_image_of_equal(const gx_texture_image_key *a, const gx_texture_image_key *b);

/** A mip level's size in texels. */
typedef struct gx_texture_level
{
   uint16_t width;
   uint16_t height;
} gx_texture_level;

/**
 * The mip chain an image at the given size has: level 0 is the image, each
 * next level halves both sides (rounded down, at least one texel), down to
 * 1x1.
 *
 * @param width        Level 0 width, 1 to #GX_TEXTURE_MAX_SIDE.
 * @param height       Level 0 height, 1 to #GX_TEXTURE_MAX_SIDE.
 * @param levels       Receives up to #GX_TEXTURE_MAX_LEVELS sizes.
 * @param max_levels   Capacity of @p levels.
 *
 * @return The chain length (0 for a bad size or no room for level 0).
 */
unsigned
gx_texture_mip_chain(unsigned width, unsigned height, gx_texture_level *levels,
                     unsigned max_levels);

/**
 * How many mip levels a texture map's sampler can ask for.
 *
 * GX's LOD range is fixed point 4.4. The sampler uses a level below 0 when
 * the minimum LOD is below 1.0, so a range that starts at or above 1.0 needs
 * no levels past 0, and one that starts at 0.0 uses the full chain. The
 * count is clamped to the chain the image actually has and to
 * #GX_TEXTURE_MAX_LEVELS.
 *
 * @param map The texture map (its size and LODs are read).
 *
 * @return The number of levels to keep, 1 to the image's chain length.
 */
unsigned
gx_texture_image_lods(const gx_texture_map *map);
