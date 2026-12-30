/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief The identity of a GX texture image, and its mip levels.
 *
 * A texture map names an image (address, size, format and, for the
 * colour-indexed formats, the palette) and a sampler (wrap, filter, LOD
 * range). Two maps with the same image and different samplers share one
 * decoded, uploaded image, so the cache key is the image alone:
 * gx_texture_image_of() gives it, and gx_texture_image_of_equal() compares
 * two.
 *
 * An image with a mip filter has smaller versions of itself behind it in guest
 * memory, each half the size of the one before (gx_texture_image_levels()). They
 * are part of the image, so the same texels used with and without them are two
 * images.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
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
   uint8_t levels;       /**< gx_texture_image_levels(). */
   uint8_t tlut_format;  /**< #gx_tlut_format; unused without a TLUT. */
   uint32_t palette;     /**< gx_texture_map.palette; unused without a TLUT. */
   uint32_t tlut_offset; /**< TLUT byte offset in TMEM, if `palette` is not known. */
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

/**
 * How many levels of an image a texture map uses, the image itself included.
 *
 * One without a mip filter, whatever the LOD range says. Otherwise all up to
 * the range's end, and none past 1x1. GX has levels only for sides that are
 * powers of two.
 *
 * @param map The texture map (its size, mip filter and LODs are read).
 *
 * @return 1 to #GX_TEXTURE_MAX_LEVELS; 1 for NULL.
 */
unsigned
gx_texture_image_levels(const gx_texture_map *map);

/** Bytes of all of a map's levels in guest memory; 0 for a bad size or format. */
uint32_t
gx_texture_image_size(const gx_texture_map *map);

/** Bytes of all of a map's levels as RGBA8, one after another. */
size_t
gx_texture_image_rgba_size(const gx_texture_map *map);

/**
 * A digest of texels or a palette. Every byte counts.
 *
 * @param texels The bytes.
 * @param size   How many: a multiple of 32, a cache line.
 */
uint32_t
gx_texture_digest(const uint8_t *texels, uint32_t size);
