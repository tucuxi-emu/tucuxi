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
         entry->frame = cache->frames;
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

/* The slot of the same image in a palette that has not been drawn for a while. */
static bool
old_palette_slot(const gx_texture_cache *cache, const gx_texture_image_key *key, uint32_t *out)
{
   bool found = false;
   if (key->palette == 0) {
      return false;
   }
   for (uint32_t i = 0; i < GX_TEXTURE_CACHE_SLOTS; i++) {
      const gx_texture_cache_entry *entry = &cache->entries[i];
      if (entry->used && entry->key.palette != 0 && entry->key.address == key->address &&
          entry->key.width == key->width && entry->key.height == key->height &&
          entry->key.format == key->format && entry->key.levels == key->levels &&
          cache->frames - entry->frame >= GX_TEXTURE_PALETTE_AGE &&
          (!found || entry->stamp < cache->entries[*out].stamp)) {
         *out = i;
         found = true;
      }
   }
   return found;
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
   if (!old_palette_slot(cache, key, &slot) && !free_slot(cache, &slot)) {
      slot = oldest_slot(cache);
      if (cache->evictions != UINT32_MAX) {
         cache->evictions++;
      }
   }
   gx_texture_cache_entry *entry = &cache->entries[slot];
   memset(entry, 0, sizeof(*entry));
   entry->key = *key;
   entry->stamp = ++cache->stamp;
   entry->frame = cache->frames;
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
gx_texture_cache_confirm(gx_texture_cache *cache, uint32_t slot, uint32_t checked, uint32_t epoch)
{
   if (cache && slot < GX_TEXTURE_CACHE_SLOTS && cache->entries[slot].used) {
      gx_texture_cache_entry *entry = &cache->entries[slot];
      entry->checked = checked;
      entry->epoch = epoch;
      entry->trusted = 0; /* A full wait: only a new image starts part way. */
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
