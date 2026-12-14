/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The shader table and its compile FIFO. */
#include "test.h"

#include <string.h>

#include "gx/shader_cache.h"

/* A distinct ID per `n`, hashed normally. */
static gx_shader_id
make_id(unsigned n)
{
   gx_shader_id id;
   memset(&id, 0, sizeof(id));
   id.key[0] = 1;
   id.key[1] = (uint8_t) n;
   id.key[2] = (uint8_t) (n >> 8);
   id.hash = gx_shader_hash(id.key, sizeof(id.key));
   return id;
}

static gx_shader_entry s_entries[16];
static uint32_t s_queue[4];
static int s_programs[8]; /* stand-ins for compiled shaders */

GX_TEST(shader_cache_queues_a_new_shader_once_and_serves_it_when_ready)
{
   gx_shader_cache cache;
   GX_CHECK(gx_shader_cache_init(&cache, s_entries, 16, s_queue, 4));
   const gx_shader_id a = make_id(1);

   gx_shader_entry *entry = gx_shader_cache_request(&cache, &a, GX_SHADER_SOURCE_OBSERVED);
   GX_CHECK(entry != NULL);
   GX_CHECK(entry->status == GX_SHADER_PENDING);
   GX_CHECK(entry->source == GX_SHADER_SOURCE_OBSERVED);
   /* The same shader again (another draw, same frame): no second request. */
   GX_CHECK(gx_shader_cache_request(&cache, &a, GX_SHADER_SOURCE_OBSERVED) == entry);
   GX_CHECK(entry->uses == 2u);
   GX_CHECK(cache.queue_count == 1u);
   GX_CHECK(cache.misses == 2u && cache.hits == 0u);

   /* End of frame: hand the request to the compiler, then the result back. */
   GX_CHECK(gx_shader_cache_next(&cache) == entry);
   GX_CHECK(gx_shader_cache_next(&cache) == NULL);
   GX_CHECK(entry->status == GX_SHADER_PENDING);
   gx_shader_cache_complete(&cache, entry, &s_programs[0]);
   GX_CHECK(entry->status == GX_SHADER_READY);

   GX_CHECK(gx_shader_cache_request(&cache, &a, GX_SHADER_SOURCE_OBSERVED) == entry);
   GX_CHECK(entry->shader == &s_programs[0]);
   GX_CHECK(cache.hits == 1u);
   GX_CHECK(gx_shader_cache_find(&cache, &a) == entry);
   const gx_shader_id unknown = make_id(2);
   GX_CHECK(gx_shader_cache_find(&cache, &unknown) == NULL);
}

GX_TEST(shader_cache_serves_requests_in_order_and_retries_when_the_queue_was_full)
{
   gx_shader_cache cache;
   GX_CHECK(gx_shader_cache_init(&cache, s_entries, 16, s_queue, 4));
   gx_shader_entry *entries[6];
   for (unsigned i = 0; i < 6; i++) {
      const gx_shader_id id = make_id(10 + i);
      entries[i] = gx_shader_cache_request(&cache, &id, GX_SHADER_SOURCE_OBSERVED);
      GX_CHECK(entries[i] != NULL);
   }
   /* Four fit in the queue; the last two wait as MISSING. */
   GX_CHECK(cache.queue_count == 4u);
   GX_CHECK(cache.queue_full == 2u);
   GX_CHECK(entries[3]->status == GX_SHADER_PENDING);
   GX_CHECK(entries[4]->status == GX_SHADER_MISSING);

   GX_CHECK(gx_shader_cache_next(&cache) == entries[0]);
   GX_CHECK(gx_shader_cache_next(&cache) == entries[1]);
   /* With room again, the next draw that needs shader 4 queues it. */
   const gx_shader_id id4 = make_id(14);
   GX_CHECK(gx_shader_cache_request(&cache, &id4, GX_SHADER_SOURCE_OBSERVED) == entries[4]);
   GX_CHECK(entries[4]->status == GX_SHADER_PENDING);
   GX_CHECK(gx_shader_cache_next(&cache) == entries[2]);
   GX_CHECK(gx_shader_cache_next(&cache) == entries[3]);
   GX_CHECK(gx_shader_cache_next(&cache) == entries[4]);
   GX_CHECK(gx_shader_cache_next(&cache) == NULL);
   GX_CHECK(entries[5]->status == GX_SHADER_MISSING);
}

GX_TEST(shader_cache_does_not_retry_failed_shaders)
{
   gx_shader_cache cache;
   GX_CHECK(gx_shader_cache_init(&cache, s_entries, 16, s_queue, 4));
   const gx_shader_id a = make_id(3);
   gx_shader_entry *entry = gx_shader_cache_request(&cache, &a, GX_SHADER_SOURCE_OBSERVED);
   GX_CHECK(gx_shader_cache_next(&cache) == entry);
   gx_shader_cache_complete(&cache, entry, NULL);
   GX_CHECK(entry->status == GX_SHADER_FAILED);
   GX_CHECK(gx_shader_cache_request(&cache, &a, GX_SHADER_SOURCE_OBSERVED) == entry);
   GX_CHECK(cache.queue_count == 0u);
   GX_CHECK(cache.misses == 2u);
}

GX_TEST(shader_cache_adds_stored_shaders_and_drops_their_queued_requests)
{
   gx_shader_cache cache;
   GX_CHECK(gx_shader_cache_init(&cache, s_entries, 16, s_queue, 4));
   const gx_shader_id stored = make_id(4);
   gx_shader_entry *entry =
      gx_shader_cache_add(&cache, &stored, GX_SHADER_SOURCE_SURVEYED, &s_programs[1]);
   GX_CHECK(entry && entry->status == GX_SHADER_READY);
   GX_CHECK(entry->source == GX_SHADER_SOURCE_SURVEYED);
   GX_CHECK(gx_shader_cache_request(&cache, &stored, GX_SHADER_SOURCE_OBSERVED) == entry);
   GX_CHECK(cache.hits == 1u);
   GX_CHECK(entry->source == GX_SHADER_SOURCE_SURVEYED);

   /* A queued shader that arrives from the store is not compiled again. */
   const gx_shader_id queued = make_id(5);
   gx_shader_entry *pending =
      gx_shader_cache_request(&cache, &queued, GX_SHADER_SOURCE_PRESET);
   GX_CHECK(gx_shader_cache_add(&cache, &queued, GX_SHADER_SOURCE_OBSERVED,
                                &s_programs[2]) == pending);
   GX_CHECK(pending->status == GX_SHADER_READY);
   GX_CHECK(pending->source == GX_SHADER_SOURCE_PRESET);
   GX_CHECK(gx_shader_cache_next(&cache) == NULL);
   GX_CHECK(gx_shader_cache_add(&cache, &queued, GX_SHADER_SOURCE_OBSERVED, NULL) == NULL);
}

GX_TEST(shader_cache_tells_colliding_hashes_apart)
{
   gx_shader_cache cache;
   GX_CHECK(gx_shader_cache_init(&cache, s_entries, 16, s_queue, 4));
   gx_shader_id a = make_id(6);
   gx_shader_id b = make_id(7);
   b.hash = a.hash; /* different keys, same hash */
   gx_shader_entry *ea = gx_shader_cache_add(&cache, &a, GX_SHADER_SOURCE_OBSERVED, &s_programs[3]);
   gx_shader_entry *eb = gx_shader_cache_add(&cache, &b, GX_SHADER_SOURCE_OBSERVED, &s_programs[4]);
   GX_CHECK(ea && eb && ea != eb);
   GX_CHECK(gx_shader_cache_find(&cache, &a)->shader == &s_programs[3]);
   GX_CHECK(gx_shader_cache_find(&cache, &b)->shader == &s_programs[4]);
   GX_CHECK(cache.count == 2u);
}

GX_TEST(shader_cache_stops_adding_at_three_quarters_full)
{
   gx_shader_cache cache;
   GX_CHECK(gx_shader_cache_init(&cache, s_entries, 16, s_queue, 4));
   for (unsigned i = 0; i < 12; i++) {
      const gx_shader_id id = make_id(100 + i);
      GX_CHECK(gx_shader_cache_add(&cache, &id, GX_SHADER_SOURCE_PRESET, &s_programs[5]));
   }
   const gx_shader_id extra = make_id(200);
   GX_CHECK(gx_shader_cache_request(&cache, &extra, GX_SHADER_SOURCE_OBSERVED) == NULL);
   GX_CHECK(cache.table_full == 1u);
   GX_CHECK(cache.count == 12u);
   /* Known shaders still resolve. */
   const gx_shader_id known = make_id(105);
   GX_CHECK(gx_shader_cache_request(&cache, &known, GX_SHADER_SOURCE_OBSERVED) != NULL);
}

GX_TEST(shader_cache_init_validates_its_storage)
{
   gx_shader_cache cache;
   GX_CHECK(!gx_shader_cache_init(&cache, s_entries, 12, s_queue, 4)); /* not a power of 2 */
   GX_CHECK(!gx_shader_cache_init(&cache, s_entries, 1, s_queue, 4));
   GX_CHECK(!gx_shader_cache_init(&cache, s_entries, 16, s_queue, 0));
   GX_CHECK(!gx_shader_cache_init(&cache, NULL, 16, s_queue, 4));
   GX_CHECK(gx_shader_cache_request(NULL, NULL, GX_SHADER_SOURCE_OBSERVED) == NULL);
   GX_CHECK(gx_shader_cache_next(NULL) == NULL);
}
