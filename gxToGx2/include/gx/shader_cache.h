/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief The shader table and its compile FIFO.
 *
 * The thread that owns GX2 (the main thread, ADR 0007) looks up each draw's
 * shader ID here. A shader not seen before is added and queued for
 * compiling; the draw uses a fallback shader meanwhile. At the end of a frame
 * the owner takes queued requests (gx_shader_cache_next()) and hands them to
 * the compile thread; finished shaders come back and are recorded with
 * gx_shader_cache_complete(). The table is only ever touched by its owner,
 * so it needs no locks: the threads exchange requests and results through
 * their own queue.
 *
 * Storage is the caller's (no allocation): a power-of-two array of entries,
 * found by open addressing on the ID hash, and a ring of queued entry
 * indices. Entries are never removed, so an index stays valid. Inserts stop
 * at three quarters full.
 *
 * Entry life: MISSING (known, not queued: the queue was full) -> PENDING
 * (queued or compiling) -> READY or FAILED. A MISSING entry is queued again
 * the next time it is requested; a FAILED one is not, so a shader the
 * compiler rejects costs one attempt.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gx/shader_id.h"

/** Where a cache entry came from (stored with it, see issue #36). */
typedef enum gx_shader_source {
   GX_SHADER_SOURCE_OBSERVED = 0, /**< A draw needed it while running. */
   GX_SHADER_SOURCE_PRESET = 1,   /**< Built-in starter set (common TEV setups). */
   GX_SHADER_SOURCE_PREDICTED = 2, /**< Predicted from the program (signature scan). */
   GX_SHADER_SOURCE_SURVEYED = 3  /**< Recorded by a host survey run. */
} gx_shader_source;

/** State of a cache entry. */
typedef enum gx_shader_status {
   GX_SHADER_EMPTY = 0, /**< Unused slot. */
   GX_SHADER_MISSING,   /**< Known, not queued yet. */
   GX_SHADER_PENDING,   /**< Queued or being compiled. */
   GX_SHADER_READY,     /**< `shader` holds the compiled program. */
   GX_SHADER_FAILED     /**< The compiler rejected it; use a fallback. */
} gx_shader_status;

/** One shader. */
typedef struct gx_shader_entry
{
   gx_shader_id id;
   uint8_t status;      /**< #gx_shader_status. */
   uint8_t source;      /**< #gx_shader_source of the first sighting. */
   uint32_t uses;       /**< Requests for it (draws that needed it). */
   void *shader;        /**< Compiled program, owned by the caller (READY). */
} gx_shader_entry;

/** The table and its FIFO. */
typedef struct gx_shader_cache
{
   gx_shader_entry *entries; /**< `capacity` slots. */
   uint32_t capacity;        /**< Power of two. */
   uint32_t count;           /**< Slots in use. */
   uint32_t *queue;          /**< Ring of entry indices waiting to compile. */
   uint32_t queue_capacity;
   uint32_t queue_head;      /**< Index of the oldest request in `queue`. */
   uint32_t queue_count;
   uint32_t hits;            /**< Requests that found a READY shader. */
   uint32_t misses;          /**< Requests that did not (fallback draws). */
   uint32_t queue_full;      /**< Requests left MISSING because the queue was full. */
   uint32_t table_full;      /**< Requests for new IDs with no room left. */
} gx_shader_cache;

/**
 * Set up a cache on caller storage. Entries are cleared.
 *
 * @param cache          Cache to set up.
 * @param entries        `capacity` entries.
 * @param capacity       A power of two, at least 2.
 * @param queue          `queue_capacity` slots for queued requests.
 * @param queue_capacity At least 1.
 *
 * @return false for NULL arguments or invalid sizes.
 */
bool
gx_shader_cache_init(gx_shader_cache *cache, gx_shader_entry *entries, uint32_t capacity,
                     uint32_t *queue, uint32_t queue_capacity);

/** The entry for an ID, or NULL if it is not in the table. */
gx_shader_entry *
gx_shader_cache_find(const gx_shader_cache *cache, const gx_shader_id *id);

/**
 * Look up the shader a draw needs, adding and queueing it if it is new.
 *
 * Counts a hit when the entry is READY and a miss otherwise. A new ID is
 * added with `source`; a new or MISSING entry is queued (PENDING) if the
 * queue has room, else left MISSING and counted in `queue_full`.
 *
 * @param cache  Cache.
 * @param id     The draw's shader ID.
 * @param source Recorded if the ID is new.
 *
 * @return The entry (check its status), or NULL if the ID is new and the
 *         table is full.
 */
gx_shader_entry *
gx_shader_cache_request(gx_shader_cache *cache, const gx_shader_id *id,
                        gx_shader_source source);

/**
 * Add a shader compiled earlier, e.g. loaded from the SD store at boot. An
 * existing entry becomes READY with `shader`; a queued one stays in the
 * queue and is skipped by gx_shader_cache_next().
 *
 * @return The entry, or NULL for NULL arguments or a full table.
 */
gx_shader_entry *
gx_shader_cache_add(gx_shader_cache *cache, const gx_shader_id *id, gx_shader_source source,
                    void *shader);

/**
 * Take the oldest queued request still PENDING (requests whose shader
 * arrived another way are dropped). The entry stays PENDING until
 * gx_shader_cache_complete().
 *
 * @return The entry to compile, or NULL when the queue is empty.
 */
gx_shader_entry *
gx_shader_cache_next(gx_shader_cache *cache);

/**
 * Record a compile result: READY with `shader`, or FAILED when it is NULL.
 */
void
gx_shader_cache_complete(gx_shader_cache *cache, gx_shader_entry *entry, void *shader);
