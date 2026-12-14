/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The shader store file format and its forgiving reader. */
#include "test.h"

#include <string.h>

#include "gx/shader_store.h"

static gx_shader_id
store_id(unsigned n)
{
   gx_shader_id id;
   memset(&id, 0, sizeof(id));
   id.key[0] = GX_SHADER_ID_VERSION;
   id.key[1] = (uint8_t) n;
   id.key[GX_SHADER_KEY_SIZE - 1] = (uint8_t) (n * 7u);
   id.hash = gx_shader_hash(id.key, sizeof(id.key));
   return id;
}

static const gx_shader_store_info s_info = { 1u, "cafeglsl-test" };

/* A store with three shaders of 8, 1 and 300 bytes from three sources. */
static uint8_t s_store[GX_SHADER_STORE_HEADER_SIZE + 3 * (GX_SHADER_STORE_ENTRY_OVERHEAD +
                                                          GX_SHADER_KEY_SIZE) + 309];
static size_t s_entry_offsets[3];

static size_t
build_store(void)
{
   static const uint8_t sizes[3] = { 8, 1, 0 };
   static const gx_shader_source sources[3] = {
      GX_SHADER_SOURCE_OBSERVED, GX_SHADER_SOURCE_PRESET, GX_SHADER_SOURCE_SURVEYED
   };
   GX_CHECK(gx_shader_store_header(s_store, &s_info));
   size_t offset = GX_SHADER_STORE_HEADER_SIZE;
   for (unsigned i = 0; i < 3; i++) {
      uint8_t binary[300];
      const uint32_t size = sizes[i] ? sizes[i] : 300u;
      for (uint32_t b = 0; b < size; b++) {
         binary[b] = (uint8_t) (i * 50u + b);
      }
      const gx_shader_id id = store_id(i + 1u);
      size_t written = 0;
      s_entry_offsets[i] = offset;
      GX_CHECK(gx_shader_store_entry(s_store + offset, sizeof(s_store) - offset, &id,
                                     sources[i], binary, size, &written));
      GX_CHECK(written == gx_shader_store_entry_size(size));
      offset += written;
   }
   GX_CHECK(offset == sizeof(s_store));
   return offset;
}

typedef struct seen
{
   unsigned count;
   unsigned stop_after;
   gx_shader_store_record records[3];
   uint8_t first_bytes[3];
} seen;

static bool
collect(void *user, const gx_shader_store_record *record)
{
   seen *s = user;
   if (s->count < 3) {
      s->records[s->count] = *record;
      s->first_bytes[s->count] = record->binary[0];
   }
   s->count++;
   return s->stop_after == 0 || s->count < s->stop_after;
}

GX_TEST(shader_store_crc32_matches_the_standard_check_value)
{
   GX_CHECK(gx_crc32((const uint8_t *) "123456789", 9) == 0xCBF43926u);
   GX_CHECK(gx_crc32(NULL, 0) == 0u);
}

GX_TEST(shader_store_round_trips_entries_and_sources)
{
   const size_t length = build_store();
   GX_CHECK(s_store[0] == 'T' && s_store[3] == 'C');
   seen s = { 0 };
   gx_shader_store_stats stats;
   GX_CHECK(gx_shader_store_read(s_store, length, &s_info, collect, &s, &stats) ==
            GX_SHADER_STORE_OK);
   GX_CHECK(s.count == 3u);
   GX_CHECK(stats.entries == 3u && stats.usable == 3u);
   GX_CHECK(stats.valid_bytes == length);
   for (unsigned i = 0; i < 3; i++) {
      const gx_shader_id id = store_id(i + 1u);
      GX_CHECK(gx_shader_id_equal(&s.records[i].id, &id));
      GX_CHECK(s.records[i].binary_usable);
      GX_CHECK(s.first_bytes[i] == (uint8_t) (i * 50u));
   }
   GX_CHECK(s.records[0].binary_size == 8u);
   GX_CHECK(s.records[1].source == GX_SHADER_SOURCE_PRESET);
   GX_CHECK(s.records[2].source == GX_SHADER_SOURCE_SURVEYED);
   GX_CHECK(s.records[2].binary_size == 300u);
}

GX_TEST(shader_store_keeps_ids_but_not_binaries_from_another_compiler)
{
   const size_t length = build_store();
   gx_shader_store_info other = s_info;
   other.compiler[0] = 'X';
   seen s = { 0 };
   gx_shader_store_stats stats;
   GX_CHECK(gx_shader_store_read(s_store, length, &other, collect, &s, &stats) ==
            GX_SHADER_STORE_OK);
   GX_CHECK(stats.entries == 3u && stats.usable == 0u);
   GX_CHECK(!s.records[0].binary_usable);

   other = s_info;
   other.generator_version = 2u;
   GX_CHECK(gx_shader_store_read(s_store, length, &other, NULL, NULL, &stats) ==
            GX_SHADER_STORE_OK);
   GX_CHECK(stats.usable == 0u);
}

GX_TEST(shader_store_rejects_bad_headers_and_other_id_versions)
{
   const size_t length = build_store();
   gx_shader_store_stats stats;
   GX_CHECK(gx_shader_store_read(s_store, GX_SHADER_STORE_HEADER_SIZE - 1, &s_info, NULL, NULL,
                                 &stats) == GX_SHADER_STORE_BAD_HEADER);
   s_store[0] ^= 0xFFu;
   GX_CHECK(gx_shader_store_read(s_store, length, &s_info, NULL, NULL, &stats) ==
            GX_SHADER_STORE_BAD_HEADER);
   s_store[0] ^= 0xFFu;
   s_store[7] = 2; /* format version */
   GX_CHECK(gx_shader_store_read(s_store, length, &s_info, NULL, NULL, &stats) ==
            GX_SHADER_STORE_BAD_HEADER);
   s_store[7] = GX_SHADER_STORE_VERSION;
   s_store[11] = GX_SHADER_ID_VERSION + 1u;
   seen s = { 0 };
   GX_CHECK(gx_shader_store_read(s_store, length, &s_info, collect, &s, &stats) ==
            GX_SHADER_STORE_OTHER_ID);
   GX_CHECK(s.count == 0u && stats.entries == 0u);
   /* A header alone is a valid, empty store. */
   s_store[11] = GX_SHADER_ID_VERSION;
   GX_CHECK(gx_shader_store_read(s_store, GX_SHADER_STORE_HEADER_SIZE, &s_info, NULL, NULL,
                                 &stats) == GX_SHADER_STORE_OK);
   GX_CHECK(stats.entries == 0u && stats.valid_bytes == GX_SHADER_STORE_HEADER_SIZE);
}

GX_TEST(shader_store_stops_at_a_cut_short_write)
{
   const size_t length = build_store();
   gx_shader_store_stats stats;
   /* The last entry lost its final bytes. */
   seen s = { 0 };
   GX_CHECK(gx_shader_store_read(s_store, length - 5, &s_info, collect, &s, &stats) ==
            GX_SHADER_STORE_TRUNCATED);
   GX_CHECK(s.count == 2u && stats.entries == 2u);
   GX_CHECK(stats.valid_bytes == s_entry_offsets[2]);
   /* Only part of the last entry's length field was written. */
   GX_CHECK(gx_shader_store_read(s_store, s_entry_offsets[2] + 2, &s_info, NULL, NULL,
                                 &stats) == GX_SHADER_STORE_TRUNCATED);
   GX_CHECK(stats.valid_bytes == s_entry_offsets[2]);
}

GX_TEST(shader_store_stops_at_a_corrupt_entry)
{
   const size_t length = build_store();
   gx_shader_store_stats stats;
   seen s = { 0 };
   /* A flipped bit in the second entry's binary fails its CRC. */
   const size_t binary_byte =
      s_entry_offsets[1] + 4u + 16u + GX_SHADER_KEY_SIZE;
   s_store[binary_byte] ^= 0x10u;
   GX_CHECK(gx_shader_store_read(s_store, length, &s_info, collect, &s, &stats) ==
            GX_SHADER_STORE_CORRUPT);
   GX_CHECK(s.count == 1u);
   GX_CHECK(stats.valid_bytes == s_entry_offsets[1]);
   s_store[binary_byte] ^= 0x10u;

   /* A key that does not match its hash fails even with a recomputed CRC. */
   uint8_t *body = s_store + s_entry_offsets[0] + 4u;
   body[16 + 5] ^= 1u;
   const size_t covered = 16u + GX_SHADER_KEY_SIZE + 8u;
   const uint32_t crc = gx_crc32(body, covered);
   body[covered + 0] = (uint8_t) (crc >> 24);
   body[covered + 1] = (uint8_t) (crc >> 16);
   body[covered + 2] = (uint8_t) (crc >> 8);
   body[covered + 3] = (uint8_t) crc;
   GX_CHECK(gx_shader_store_read(s_store, length, &s_info, NULL, NULL, &stats) ==
            GX_SHADER_STORE_CORRUPT);
   GX_CHECK(stats.entries == 0u);

   /* An absurd length is corruption, not truncation. */
   build_store();
   s_store[s_entry_offsets[2]] = 0x7Fu;
   GX_CHECK(gx_shader_store_read(s_store, length, &s_info, NULL, NULL, &stats) ==
            GX_SHADER_STORE_CORRUPT);
}

GX_TEST(shader_store_callback_can_stop_reading)
{
   const size_t length = build_store();
   seen s = { 0 };
   s.stop_after = 2;
   gx_shader_store_stats stats;
   GX_CHECK(gx_shader_store_read(s_store, length, &s_info, collect, &s, &stats) ==
            GX_SHADER_STORE_OK);
   GX_CHECK(s.count == 2u && stats.entries == 2u);
}

GX_TEST(shader_store_entry_rejects_bad_arguments)
{
   uint8_t out[GX_SHADER_STORE_ENTRY_OVERHEAD + GX_SHADER_KEY_SIZE + 4];
   const gx_shader_id id = store_id(9);
   const uint8_t binary[4] = { 1, 2, 3, 4 };
   size_t written = 0;
   GX_CHECK(!gx_shader_store_entry(out, sizeof(out) - 1, &id, GX_SHADER_SOURCE_OBSERVED,
                                   binary, 4, &written));
   GX_CHECK(!gx_shader_store_entry(out, sizeof(out), &id, GX_SHADER_SOURCE_OBSERVED, binary,
                                   0, &written));
   GX_CHECK(gx_shader_store_entry(out, sizeof(out), &id, GX_SHADER_SOURCE_OBSERVED, binary, 4,
                                  &written));
   GX_CHECK(written == sizeof(out));
   GX_CHECK(!gx_shader_store_header(NULL, &s_info));
}

/* Boot: usable binaries go into the cache ready; stale ones are queued to be
 * compiled again, keeping their source. */
typedef struct boot
{
   gx_shader_cache *cache;
   int program;
} boot;

static bool
load_into_cache(void *user, const gx_shader_store_record *record)
{
   boot *b = user;
   if (record->binary_usable) {
      gx_shader_cache_add(b->cache, &record->id, (gx_shader_source) record->source, &b->program);
   } else {
      gx_shader_cache_request(b->cache, &record->id, (gx_shader_source) record->source);
   }
   return true;
}

GX_TEST(shader_store_loads_into_the_cache_at_boot)
{
   static gx_shader_entry entries[16];
   static uint32_t queue[4];
   gx_shader_cache cache;
   const size_t length = build_store();

   GX_CHECK(gx_shader_cache_init(&cache, entries, 16, queue, 4));
   boot b = { &cache, 0 };
   GX_CHECK(gx_shader_store_read(s_store, length, &s_info, load_into_cache, &b, NULL) ==
            GX_SHADER_STORE_OK);
   const gx_shader_id id2 = store_id(2);
   GX_CHECK(gx_shader_cache_find(&cache, &id2)->status == GX_SHADER_READY);
   GX_CHECK(cache.queue_count == 0u);

   gx_shader_store_info other = s_info;
   other.generator_version = 9u;
   GX_CHECK(gx_shader_cache_init(&cache, entries, 16, queue, 4));
   GX_CHECK(gx_shader_store_read(s_store, length, &other, load_into_cache, &b, NULL) ==
            GX_SHADER_STORE_OK);
   GX_CHECK(cache.queue_count == 3u);
   const gx_shader_entry *recompile = gx_shader_cache_next(&cache);
   GX_CHECK(recompile && recompile->source == GX_SHADER_SOURCE_OBSERVED);
}
