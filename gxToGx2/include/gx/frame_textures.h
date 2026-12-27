/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief The textures a frame's draws sample, decoded for a renderer.
 *
 * Frames carry texture map descriptions (address, size, format, sampler),
 * not texels: those live in guest memory and TMEM. A renderer on another
 * thread must not read either (ADR 0007), so the thread that owns the guest
 * decodes the textures when it hands a frame over:
 * gx_frame_textures_build() decodes every image the frame's draws sample,
 * once each, into a caller pool as linear RGBA8, and records which decoded
 * texture each state's texture map uses.
 *
 * Images are told apart by address, size, format and TLUT; two maps with the
 * same image but different samplers (wrap, filter) share one decoded
 * texture, and the renderer takes the sampler from the draw's state.
 *
 * A texture that cannot be decoded (unreadable memory, missing palette) or
 * does not fit the pool is recorded with `decoded` false and counted; the
 * renderer then binds a fallback. Palettes are read from TMEM as it is at
 * the handoff, so a palette reloaded between two draws of one frame decodes
 * with the later one.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gx/draw.h"
#include "gx/texture_cache.h"

/** Distinct textures one frame can carry. A menu may draw every letter of its
 *  text as an image of its own; an index has to stay below
 *  #GX_FRAME_NO_TEXTURE. */
#define GX_FRAME_MAX_TEXTURES 160u
/** "No texture" in gx_frame_textures.index. */
#define GX_FRAME_NO_TEXTURE 0xFFu
/** "No cache slot" in gx_frame_texture.cache_slot. */
#define GX_FRAME_NO_SLOT 0xFFFFu

/** One decoded image. */
typedef struct gx_frame_texture
{
   gx_texture_map map;  /**< The map it was decoded from (image fields identify it). */
   uint32_t offset;     /**< Byte offset of its RGBA8 texels in the pool, level after level. */
   uint16_t cache_slot; /**< gx_texture_cache slot holding it, or #GX_FRAME_NO_SLOT
                         *   (it was not decoded, so it has no place). */
   bool decoded;        /**< false: undecodable or no room; use a fallback. */
   uint8_t state;       /**< #GX_FRAME_TEXTURE_NEW or #GX_FRAME_TEXTURE_CACHED. */
} gx_frame_texture;

/** A frame texture's state. */
enum {
   /** Decoded for this frame: the renderer uploads it (or re-uploads it). */
   GX_FRAME_TEXTURE_NEW = 0,
   /** The renderer already holds this image; nothing is in the pool. */
   GX_FRAME_TEXTURE_CACHED = 1,
   /** A copy of the EFB, which the renderer made itself: `cache_slot` is its
    *  place among those (#GX_EFB_TEXTURES), not in the texture cache. */
   GX_FRAME_TEXTURE_EFB = 2
};

/** A frame's decoded textures. */
typedef struct gx_frame_textures
{
   uint32_t count;      /**< Entries in `textures`. */
   gx_frame_texture textures[GX_FRAME_MAX_TEXTURES];
   /** Texture used by state s's map m, or GX_FRAME_NO_TEXTURE. */
   uint8_t index[GX_FRAME_MAX_STATES][GX_TEXMAPS];
   /** Where the renderer keeps what each of the frame's copies makes, or
    *  #GX_FRAME_NO_TEXTURE for one it does not make a texture of. */
   uint8_t copy_slot[GX_FRAME_MAX_COPIES];
   const uint8_t *pool; /**< The texels (the pool given to the build). */
   size_t pool_used;    /**< Bytes of the pool in use. */
   uint32_t failed;     /**< Images not decoded: no room or undecodable. */
   uint32_t dropped;    /**< Maps left without a texture: more than #GX_FRAME_MAX_TEXTURES images. */
   uint32_t cached;     /**< Images the renderer already held (cached builds). */
} gx_frame_textures;

/**
 * Decode the textures a frame's states sample.
 *
 * @param[out] out  Receives the textures and the per-state index.
 * @param frame     The frame (its states' `texmaps` and `maps`).
 * @param builder   The builder that made it, for guest memory and TMEM
 *                  (gx_frame_builder_decode_texture()).
 * @param pool      RGBA8 storage, owned by the caller.
 * @param pool_size Its size in bytes.
 *
 * @return false for NULL arguments; otherwise true, with failures counted.
 */
bool
gx_frame_textures_build(gx_frame_textures *out, const gx_frame *frame,
                        const gx_frame_builder *builder, uint8_t *pool, size_t pool_size);

/**
 * As gx_frame_textures_build(), but skips the images in a cache of what the
 * renderer already holds.
 *
 * An image the cache has (gx_texture_cache_lookup()) is recorded with
 * state #GX_FRAME_TEXTURE_CACHED and no texels, so it costs no decode time
 * and no pool space; a new one is decoded and taken into the cache
 * (gx_texture_cache_take()). With a NULL cache this is
 * gx_frame_textures_build().
 *
 * @param[out] out  Receives the textures and the per-state index.
 * @param frame     The frame (its states' `texmaps` and `maps`).
 * @param builder   The builder that made it, for guest memory and TMEM.
 * @param pool      RGBA8 storage for the decodes, owned by the caller.
 * @param pool_size Its size in bytes.
 * @param cache     What the renderer already holds, or NULL.
 *
 * @return false for NULL arguments other than `cache`; otherwise true, with
 *         failures counted.
 */
bool
gx_frame_textures_build_cached(gx_frame_textures *out, const gx_frame *frame,
                               const gx_frame_builder *builder, uint8_t *pool,
                               size_t pool_size, gx_texture_cache *cache);

/** The RGBA8 texels of a decoded texture. */
const uint8_t *
gx_frame_texture_texels(const gx_frame_textures *textures, const gx_frame_texture *texture);
