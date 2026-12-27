/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Which decoded textures the renderer already holds, so a frame only
 *        uploads the images it has not seen.
 *
 * Without a cache every frame decodes every texture it samples and uploads
 * it as RGBA8 again, which real games feel: a frame that samples 32 512x512
 * images touches 32 MiB per frame. gx_frame_textures_build() already decodes
 * each image once per frame; this cache remembers the images the renderer
 * holds from earlier frames, so those are not decoded again.
 *
 * The cache keys images by gx_texture_image_of(): address, size, format and
 * palette. It does not see the guest write new texels to an address it
 * holds. A guest that does so invalidates TMEM before it draws with them, so
 * the frame's build compares the texels of an image with those it decoded
 * the first time it is sampled after an invalidate. The frame builder is
 * told when a TLUT load changed a palette, which invalidates every image that
 * reads it.
 *
 * The cache keeps a fixed number of entries; the least recently used is
 * replaced when a new image arrives. It is plain data: no locking. The
 * renderer and the thread that owns it change it, one owner at a time.
 *
 * This file is host-testable: it never touches GX2.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gx/texture_image.h"

/** Images the cache can hold: more than a frame can sample, or a frame would
 *  push out its own. With #GX_EFB_TEXTURES they are numbered in a byte. */
#define GX_TEXTURE_CACHE_SLOTS 224u

/** No entry, as a cache index. */
#define GX_TEXTURE_CACHE_NONE 0xFFFFu

/** One cached image. */
typedef struct gx_texture_cache_entry
{
   gx_texture_image_key key;
   uint8_t levels;      /**< Mip levels uploaded, 1 or more. */
   uint32_t stamp;      /**< Last use (a generation counter). */
   uint32_t contents;   /**< Digest of the texels it was decoded from. */
   uint32_t checked;    /**< The builder's invalidates when they were last compared. */
   bool used;           /**< false: the slot is free. */
} gx_texture_cache_entry;

/** Textures copied from the EFB that the renderer can hold. */
#define GX_EFB_TEXTURES 16u

/** One texture that is a copy of the EFB (gx/efb_textures.h). */
typedef struct gx_efb_texture
{
   uint32_t address;    /**< Where in guest memory the copy belongs. */
   uint16_t width;
   uint16_t height;
   uint8_t format;      /**< GX_TF_*. */
   bool used;
   uint32_t stamp;      /**< Last use. */
   uint32_t contents;   /**< Digest of guest memory there when it was copied. */
} gx_efb_texture;

/** The cache. */
typedef struct gx_texture_cache
{
   gx_texture_cache_entry entries[GX_TEXTURE_CACHE_SLOTS];
   gx_efb_texture efb[GX_EFB_TEXTURES]; /**< Copies of the EFB held. */
   uint32_t stamp;      /**< Incremented per lookup. */
   uint32_t hits;       /**< Lookups that found an image. */
   uint32_t misses;     /**< Lookups that did not. */
   uint32_t evictions;  /**< Entries replaced for room. */
   uint32_t invalidated; /**< Entries dropped as stale. */
} gx_texture_cache;

/** Reset the cache to empty and its counters to zero. */
void
gx_texture_cache_reset(gx_texture_cache *cache);

/**
 * The slot holding an image, marked as just used.
 *
 * @param cache    The cache.
 * @param key      Image identity.
 * @param[out] out Receives the slot index, or #GX_TEXTURE_CACHE_NONE.
 *
 * @return true if the image is cached; @p out then holds its slot.
 */
bool
gx_texture_cache_lookup(gx_texture_cache *cache, const gx_texture_image_key *key, uint32_t *out);

/**
 * Take ownership of a slot for an image: the free one, or the least recently
 * used. Any image in that slot is gone.
 *
 * @param cache The cache.
 * @param key   Image identity (the slot is not looked up by it).
 * @param levels Mip levels, at least 1.
 * @param[out] out Receives the slot index.
 *
 * @return false only for NULL arguments.
 */
bool
gx_texture_cache_take(gx_texture_cache *cache, const gx_texture_image_key *key, uint8_t levels,
                      uint32_t *out);

/** Record the texels a slot's image has, and when they were looked at. */
void
gx_texture_cache_set_contents(gx_texture_cache *cache, uint32_t slot, uint32_t contents,
                              uint32_t checked);

/** Update the slot's mip level count after a re-upload at another count. */
void
gx_texture_cache_set_levels(gx_texture_cache *cache, uint32_t slot, uint8_t levels);

/** The record for a slot, or NULL: for the renderer to compare levels. */
const gx_texture_cache_entry *
gx_texture_cache_get(const gx_texture_cache *cache, uint32_t slot);

/** Drop an image: it is stale, or it does not fit any more. */
void
gx_texture_cache_drop(gx_texture_cache *cache, uint32_t slot);

/**
 * Drop every image stored at an address (the guest rewrote its texels).
 *
 * @return The number of entries dropped.
 */
uint32_t
gx_texture_cache_invalidate(gx_texture_cache *cache, uint32_t address);

/**
 * Drop every colour-indexed image that reads a palette at a TLUT offset: the
 * guest loaded a new palette there.
 *
 * @return The number of entries dropped.
 */
uint32_t
gx_texture_cache_invalidate_tlut(gx_texture_cache *cache, uint32_t tlut_offset);
