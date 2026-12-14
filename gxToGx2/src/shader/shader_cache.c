/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Shader table (open addressing) and compile FIFO.
 */

#include "gx/shader_cache.h"

#include <stddef.h>
#include <string.h>

bool
gx_shader_cache_init(gx_shader_cache *cache, gx_shader_entry *entries, uint32_t capacity,
                     uint32_t *queue, uint32_t queue_capacity)
{
   if (!cache || !entries || !queue || capacity < 2u || (capacity & (capacity - 1u)) != 0 ||
       queue_capacity == 0) {
      return false;
   }
   memset(cache, 0, sizeof(*cache));
   memset(entries, 0, (size_t) capacity * sizeof(entries[0]));
   cache->entries = entries;
   cache->capacity = capacity;
   cache->queue = queue;
   cache->queue_capacity = queue_capacity;
   return true;
}

/* The slot holding `id`, or the empty slot where it would go. Linear probing;
 * the table never fills completely (inserts stop at 3/4), so this ends. */
static uint32_t
probe(const gx_shader_cache *cache, const gx_shader_id *id)
{
   const uint32_t mask = cache->capacity - 1u;
   uint32_t slot = (uint32_t) (id->hash ^ (id->hash >> 32)) & mask;
   while (cache->entries[slot].status != GX_SHADER_EMPTY &&
          !gx_shader_id_equal(&cache->entries[slot].id, id)) {
      slot = (slot + 1u) & mask;
   }
   return slot;
}

gx_shader_entry *
gx_shader_cache_find(const gx_shader_cache *cache, const gx_shader_id *id)
{
   if (!cache || !id) {
      return NULL;
   }
   gx_shader_entry *entry = &cache->entries[probe(cache, id)];
   return entry->status == GX_SHADER_EMPTY ? NULL : entry;
}

/* Insert a new entry in its empty slot, if the table has room. */
static gx_shader_entry *
insert(gx_shader_cache *cache, uint32_t slot, const gx_shader_id *id, gx_shader_source source)
{
   if ((cache->count + 1u) * 4u > cache->capacity * 3u) {
      return NULL;
   }
   gx_shader_entry *entry = &cache->entries[slot];
   memset(entry, 0, sizeof(*entry));
   entry->id = *id;
   entry->status = GX_SHADER_MISSING;
   entry->source = (uint8_t) source;
   cache->count++;
   return entry;
}

/* Queue a MISSING entry if there is room. */
static void
enqueue(gx_shader_cache *cache, gx_shader_entry *entry)
{
   if (cache->queue_count == cache->queue_capacity) {
      cache->queue_full++;
      return;
   }
   const uint32_t tail = (cache->queue_head + cache->queue_count) % cache->queue_capacity;
   cache->queue[tail] = (uint32_t) (entry - cache->entries);
   cache->queue_count++;
   entry->status = GX_SHADER_PENDING;
}

gx_shader_entry *
gx_shader_cache_request(gx_shader_cache *cache, const gx_shader_id *id,
                        gx_shader_source source)
{
   if (!cache || !id) {
      return NULL;
   }
   const uint32_t slot = probe(cache, id);
   gx_shader_entry *entry = &cache->entries[slot];
   if (entry->status == GX_SHADER_EMPTY) {
      entry = insert(cache, slot, id, source);
      if (!entry) {
         cache->table_full++;
         cache->misses++;
         return NULL;
      }
   }
   entry->uses++;
   if (entry->status == GX_SHADER_READY) {
      cache->hits++;
      return entry;
   }
   cache->misses++;
   if (entry->status == GX_SHADER_MISSING) {
      enqueue(cache, entry);
   }
   return entry;
}

gx_shader_entry *
gx_shader_cache_add(gx_shader_cache *cache, const gx_shader_id *id, gx_shader_source source,
                    void *shader)
{
   if (!cache || !id || !shader) {
      return NULL;
   }
   const uint32_t slot = probe(cache, id);
   gx_shader_entry *entry = &cache->entries[slot];
   if (entry->status == GX_SHADER_EMPTY) {
      entry = insert(cache, slot, id, source);
      if (!entry) {
         cache->table_full++;
         return NULL;
      }
   }
   entry->status = GX_SHADER_READY;
   entry->shader = shader;
   return entry;
}

gx_shader_entry *
gx_shader_cache_next(gx_shader_cache *cache)
{
   if (!cache) {
      return NULL;
   }
   while (cache->queue_count > 0) {
      gx_shader_entry *entry = &cache->entries[cache->queue[cache->queue_head]];
      cache->queue_head = (cache->queue_head + 1u) % cache->queue_capacity;
      cache->queue_count--;
      if (entry->status == GX_SHADER_PENDING) {
         return entry;
      }
   }
   return NULL;
}

void
gx_shader_cache_complete(gx_shader_cache *cache, gx_shader_entry *entry, void *shader)
{
   if (!cache || !entry) {
      return;
   }
   entry->shader = shader;
   entry->status = shader ? GX_SHADER_READY : GX_SHADER_FAILED;
}
