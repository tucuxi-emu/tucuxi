/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief The decoded-texture cache's bookkeeping.
 */

#include "gx/texture_cache.h"

#include <string.h>

void
gx_texture_cache_reset(gx_texture_cache *cache)
{
   if (cache) {
      memset(cache, 0, sizeof(*cache));
   }
}

bool
gx_texture_cache_lookup(gx_texture_cache *cache, const gx_texture_image_key *key, uint32_t *out)
{
   if (!cache || !key) {
      return false;
   }
   for (uint32_t i = 0; i < GX_TEXTURE_CACHE_SLOTS; i++) {
      gx_texture_cache_entry *entry = &cache->entries[i];
      if (entry->used && gx_texture_image_of_equal(&entry->key, key)) {
         entry->stamp = ++cache->stamp;
         cache->hits++;
         if (out) {
            *out = i;
         }
         return true;
      }
   }
   cache->misses++;
   return false;
}

/* A free slot: the first never used. */
static bool
free_slot(const gx_texture_cache *cache, uint32_t *out)
{
   for (uint32_t i = 0; i < GX_TEXTURE_CACHE_SLOTS; i++) {
      if (!cache->entries[i].used) {
         *out = i;
         return true;
      }
   }
   return false;
}

/* The least recently used slot. */
static uint32_t
oldest_slot(const gx_texture_cache *cache)
{
   uint32_t oldest = 0;
   for (uint32_t i = 1; i < GX_TEXTURE_CACHE_SLOTS; i++) {
      if (cache->entries[i].stamp < cache->entries[oldest].stamp) {
         oldest = i;
      }
   }
   return oldest;
}

bool
gx_texture_cache_take(gx_texture_cache *cache, const gx_texture_image_key *key, uint32_t *out)
{
   if (!cache || !key) {
      return false;
   }
   uint32_t slot;
   if (!free_slot(cache, &slot)) {
      slot = oldest_slot(cache);
      if (cache->evictions != UINT32_MAX) {
         cache->evictions++;
      }
   }
   gx_texture_cache_entry *entry = &cache->entries[slot];
   memset(entry, 0, sizeof(*entry));
   entry->key = *key;
   entry->stamp = ++cache->stamp;
   entry->used = true;
   if (out) {
      *out = slot;
   }
   return true;
}

void
gx_texture_cache_set_contents(gx_texture_cache *cache, uint32_t slot, uint32_t contents,
                              uint32_t checked, uint32_t epoch)
{
   if (cache && slot < GX_TEXTURE_CACHE_SLOTS && cache->entries[slot].used) {
      gx_texture_cache_entry *entry = &cache->entries[slot];
      entry->contents = contents;
      entry->checked = checked;
      entry->epoch = epoch;
      /* Images that arrive together are not all read again in one frame. */
      entry->trusted = slot % (GX_TEXTURE_TRUSTED_CHECKS + 1u);
   }
}

void
gx_texture_cache_trust(gx_texture_cache *cache, uint32_t slot, uint32_t checked)
{
   if (cache && slot < GX_TEXTURE_CACHE_SLOTS && cache->entries[slot].used) {
      cache->entries[slot].checked = checked;
      cache->entries[slot].trusted++;
   }
}

const gx_texture_cache_entry *
gx_texture_cache_get(const gx_texture_cache *cache, uint32_t slot)
{
   if (!cache || slot >= GX_TEXTURE_CACHE_SLOTS || !cache->entries[slot].used) {
      return NULL;
   }
   return &cache->entries[slot];
}

void
gx_texture_cache_drop(gx_texture_cache *cache, uint32_t slot)
{
   if (cache && slot < GX_TEXTURE_CACHE_SLOTS && cache->entries[slot].used) {
      memset(&cache->entries[slot], 0, sizeof(cache->entries[slot]));
   }
}

uint32_t
gx_texture_cache_invalidate(gx_texture_cache *cache, uint32_t address)
{
   if (!cache) {
      return 0;
   }
   uint32_t dropped = 0;
   for (uint32_t i = 0; i < GX_TEXTURE_CACHE_SLOTS; i++) {
      gx_texture_cache_entry *entry = &cache->entries[i];
      if (entry->used && entry->key.address == address) {
         memset(entry, 0, sizeof(*entry));
         dropped++;
      }
   }
   cache->invalidated += dropped;
   return dropped;
}

uint32_t
gx_texture_cache_invalidate_tlut(gx_texture_cache *cache, uint32_t tlut_offset)
{
   if (!cache) {
      return 0;
   }
   uint32_t dropped = 0;
   for (uint32_t i = 0; i < GX_TEXTURE_CACHE_SLOTS; i++) {
      gx_texture_cache_entry *entry = &cache->entries[i];
      if (entry->used && gx_texture_uses_tlut(entry->key.format) &&
          entry->key.tlut_offset == tlut_offset) {
         memset(entry, 0, sizeof(*entry));
         dropped++;
      }
   }
   cache->invalidated += dropped;
   return dropped;
}
