/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Decoding a frame's textures for a renderer on another thread.
 */

#include "gx/frame_textures.h"

#include <string.h>

#include "gx/efb_textures.h"
#include "gx/texture_image.h"

/* Same image: address, size, format and palette (not the sampler). */
static bool
same_image(const gx_texture_map *a, const gx_texture_map *b)
{
   if (a->address != b->address) {
      return false; /* Asked for every image of a frame, about every state. */
   }
   gx_texture_image_key ka;
   gx_texture_image_key kb;
   return gx_texture_image_of(a, &ka) && gx_texture_image_of(b, &kb) &&
          gx_texture_image_of_equal(&ka, &kb);
}

/* The index of a map's image in the build's list, or GX_FRAME_NO_TEXTURE. */
static uint8_t
listed(const gx_frame_textures *out, const gx_texture_map *map)
{
   for (uint32_t i = 0; i < out->count; i++) {
      if (same_image(&out->textures[i].map, map)) {
         return (uint8_t) i;
      }
   }
   return GX_FRAME_NO_TEXTURE;
}

/* An entry for a map: the one already listed for its image, or a new one
 * (out->count is then the index it will take). */
static gx_frame_texture *
entry_for(gx_frame_textures *out, const gx_texture_map *map)
{
   const uint8_t index = listed(out, map);
   if (index != GX_FRAME_NO_TEXTURE) {
      return &out->textures[index];
   }
   if (out->count == GX_FRAME_MAX_TEXTURES) {
      out->dropped++;
      return NULL;
   }
   gx_frame_texture *texture = &out->textures[out->count++];
   memset(texture, 0, sizeof(*texture));
   texture->map = *map;
   texture->cache_slot = GX_FRAME_NO_SLOT;
   return texture;
}

/* One step of the digest. For a given sum every word gives another result. */
static inline uint32_t
digest_word(uint32_t sum, uint32_t word)
{
   sum = (sum ^ word) * 16777619u;
   return sum << 13 | sum >> 19;
}

/* A digest of all of an image's texels in guest memory; 0 if they are not
 * readable. Every word counts: a guest may redraw one letter of a screen. */
static uint32_t
digest(const gx_frame_builder *builder, const gx_texture_map *map)
{
   const uint32_t size = gx_texture_image_size(map);
   const uint8_t *texels = size != 0 && builder->memory_read
                              ? builder->memory_read(builder->memory_user, map->address, size)
                              : NULL;
   if (!texels) {
      return 0;
   }
   /* Texels come in blocks of 32 bytes, a cache line. A frame may sample
    * megabytes, most of the time spent waiting for memory: ask for the lines
    * ahead, and keep four sums so that none waits for the one before. */
   uint32_t sum[4] = { 2166136261u, 0x9E3779B1u, 0x85EBCA77u, 0xC2B2AE3Du };
   for (uint32_t i = 0; i + 32u <= size; i += 32u) {
      uint32_t words[8];
      __builtin_prefetch(texels + i + 128u);
      memcpy(words, texels + i, sizeof(words));
      for (unsigned n = 0; n < 4; n++) {
         sum[n] = digest_word(digest_word(sum[n], words[n]), words[n + 4u]);
      }
   }
   return digest_word(digest_word(digest_word(sum[0], sum[1]), sum[2]), sum[3]);
}

/* Whether the image in a slot still has the texels it was decoded from. They
 * are only read when the guest has invalidated TMEM since the last look, and
 * then only if they may have been written, or were trusted for long enough. */
static bool
still_current(gx_texture_cache *cache, uint32_t slot, const gx_texture_map *map,
              const gx_frame_builder *builder, uint32_t epoch)
{
   const gx_texture_cache_entry *entry = gx_texture_cache_get(cache, slot);
   if (entry->checked == builder->texture_invalidates) {
      return true;
   }
   if (builder->memory_written && entry->trusted < GX_TEXTURE_TRUSTED_CHECKS &&
       !builder->memory_written(builder->memory_user, map->address, gx_texture_image_size(map),
                                entry->epoch)) {
      gx_texture_cache_trust(cache, slot, builder->texture_invalidates);
      return true;
   }
   cache->compared++;
   if (digest(builder, map) != entry->contents) {
      return false;
   }
   gx_texture_cache_set_contents(cache, slot, entry->contents, builder->texture_invalidates,
                                 epoch);
   return true;
}

/* The index of a map's image, decoding it on first use. */
static uint8_t
texture_for(gx_frame_textures *out, const gx_texture_map *map, const gx_frame_builder *builder,
            uint8_t *pool, size_t pool_size, gx_texture_cache *cache, uint32_t epoch)
{
   const uint8_t index = listed(out, map);
   if (index != GX_FRAME_NO_TEXTURE) {
      return index;
   }
   gx_texture_image_key key;
   uint32_t slot = 0;
   if (cache && gx_efb_textures_find(cache, map, builder, &slot)) {
      gx_frame_texture *texture = entry_for(out, map);
      if (!texture) {
         return GX_FRAME_NO_TEXTURE;
      }
      texture->cache_slot = (uint16_t) slot;
      texture->state = GX_FRAME_TEXTURE_EFB;
      return (uint8_t) (out->count - 1u);
   }
   bool held = cache && gx_texture_image_of(map, &key) &&
               gx_texture_cache_lookup(cache, &key, &slot);
   if (held && !still_current(cache, slot, map, builder, epoch)) {
      gx_texture_cache_drop(cache, slot);
      cache->invalidated++;
      held = false;
   }
   if (held) {
      gx_frame_texture *texture = entry_for(out, map);
      if (!texture) {
         return GX_FRAME_NO_TEXTURE;
      }
      texture->cache_slot = (uint16_t) slot;
      texture->state = GX_FRAME_TEXTURE_CACHED;
      out->cached++;
      return (uint8_t) (out->count - 1u);
   }

   gx_frame_texture *texture = entry_for(out, map);
   if (!texture) {
      return GX_FRAME_NO_TEXTURE;
   }
   texture->state = GX_FRAME_TEXTURE_NEW;
   /* A build without a cache has no slots; the renderer then indexes its
    * textures by the frame's texture index. */
   texture->cache_slot = cache ? GX_FRAME_NO_SLOT : (uint16_t) (out->count - 1u);
   const size_t bytes = gx_texture_image_rgba_size(map);
   if (bytes != 0 && bytes <= pool_size - out->pool_used) {
      texture->offset = (uint32_t) out->pool_used;
      /* Before the decode: texels the guest writes meanwhile then differ. */
      const uint32_t contents = cache ? digest(builder, map) : 0;
      if (gx_frame_builder_decode_texture(builder, map, pool + out->pool_used, bytes)) {
         texture->decoded = true;
         out->pool_used += bytes;
         if (cache && gx_texture_image_of(map, &key) &&
             gx_texture_cache_take(cache, &key, &slot)) {
            texture->cache_slot = (uint16_t) slot;
            gx_texture_cache_set_contents(cache, slot, contents, builder->texture_invalidates,
                                          epoch);
         }
      }
   }
   if (!texture->decoded) {
      out->failed++;
   }
   return (uint8_t) (out->count - 1u);
}

static bool
build(gx_frame_textures *out, const gx_frame *frame, const gx_frame_builder *builder,
      uint8_t *pool, size_t pool_size, gx_texture_cache *cache)
{
   if (!out || !frame || !builder || (!pool && pool_size != 0)) {
      return false;
   }
   out->count = 0;
   out->pool = pool;
   out->pool_used = 0;
   out->failed = 0;
   out->dropped = 0;
   out->cached = 0;
   memset(out->index, GX_FRAME_NO_TEXTURE, sizeof(out->index));
   memset(out->copy_slot, GX_FRAME_NO_TEXTURE, sizeof(out->copy_slot));
   if (cache) {
      /* Before the lookups: a draw may sample a copy made in its own frame. */
      gx_efb_textures_take(cache, frame, builder, out->copy_slot);
   }
   /* Ended before any texel is read: a write from now on is a later one. */
   const uint32_t epoch =
      cache && builder->memory_epoch ? builder->memory_epoch(builder->memory_user) : 0u;
   const uint32_t states =
      frame->state_count > GX_FRAME_MAX_STATES ? GX_FRAME_MAX_STATES : frame->state_count;
   for (uint32_t s = 0; s < states; s++) {
      const gx_draw_state *state = &frame->states[s];
      for (unsigned m = 0; m < GX_TEXMAPS; m++) {
         if (state->texmaps & (1u << m)) {
            out->index[s][m] = texture_for(out, &state->maps[m], builder, pool, pool_size, cache,
                                           epoch);
         }
      }
   }
   return true;
}

bool
gx_frame_textures_build(gx_frame_textures *out, const gx_frame *frame,
                        const gx_frame_builder *builder, uint8_t *pool, size_t pool_size)
{
   return build(out, frame, builder, pool, pool_size, NULL);
}

bool
gx_frame_textures_build_cached(gx_frame_textures *out, const gx_frame *frame,
                               const gx_frame_builder *builder, uint8_t *pool, size_t pool_size,
                               gx_texture_cache *cache)
{
   return build(out, frame, builder, pool, pool_size, cache);
}

const uint8_t *
gx_frame_texture_texels(const gx_frame_textures *textures, const gx_frame_texture *texture)
{
   if (!textures || !texture || !texture->decoded || !textures->pool) {
      return NULL;
   }
   return textures->pool + texture->offset;
}
