/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Shader store encoding and forgiving reader.
 */

#include "gx/shader_store.h"

#include <string.h>

static void
write_be16(uint8_t *p, uint16_t v)
{
   p[0] = (uint8_t) (v >> 8);
   p[1] = (uint8_t) v;
}

static void
write_be32(uint8_t *p, uint32_t v)
{
   p[0] = (uint8_t) (v >> 24);
   p[1] = (uint8_t) (v >> 16);
   p[2] = (uint8_t) (v >> 8);
   p[3] = (uint8_t) v;
}

static void
write_be64(uint8_t *p, uint64_t v)
{
   write_be32(p, (uint32_t) (v >> 32));
   write_be32(p + 4, (uint32_t) v);
}

static uint16_t
read_be16(const uint8_t *p)
{
   return (uint16_t) (((uint32_t) p[0] << 8) | p[1]);
}

static uint32_t
read_be32(const uint8_t *p)
{
   return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | p[3];
}

static uint64_t
read_be64(const uint8_t *p)
{
   return ((uint64_t) read_be32(p) << 32) | read_be32(p + 4);
}

uint32_t
gx_crc32(const uint8_t *bytes, size_t size)
{
   uint32_t crc = 0xFFFFFFFFu;
   for (size_t i = 0; i < size; i++) {
      crc ^= bytes[i];
      for (unsigned bit = 0; bit < 8; bit++) {
         crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
      }
   }
   return ~crc;
}

bool
gx_shader_store_header(uint8_t out[GX_SHADER_STORE_HEADER_SIZE],
                       const gx_shader_store_info *info)
{
   if (!out || !info) {
      return false;
   }
   memset(out, 0, GX_SHADER_STORE_HEADER_SIZE);
   write_be32(out + 0, GX_SHADER_STORE_MAGIC);
   write_be32(out + 4, GX_SHADER_STORE_VERSION);
   write_be32(out + 8, GX_SHADER_ID_VERSION);
   write_be32(out + 12, info->generator_version);
   memcpy(out + 16, info->compiler, GX_SHADER_STORE_TAG_SIZE);
   return true;
}

size_t
gx_shader_store_entry_size(uint32_t binary_size)
{
   return GX_SHADER_STORE_ENTRY_OVERHEAD + GX_SHADER_KEY_SIZE + (size_t) binary_size;
}

bool
gx_shader_store_entry(uint8_t *out, size_t capacity, const gx_shader_id *id,
                      gx_shader_source source, const uint8_t *binary, uint32_t binary_size,
                      size_t *written)
{
   if (!out || !id || !binary || !written || binary_size == 0 ||
       binary_size > GX_SHADER_STORE_MAX_BINARY) {
      return false;
   }
   const size_t size = gx_shader_store_entry_size(binary_size);
   if (capacity < size) {
      return false;
   }
   write_be32(out, (uint32_t) (size - 4u));
   uint8_t *body = out + 4;
   write_be64(body + 0, id->hash);
   write_be16(body + 8, GX_SHADER_KEY_SIZE);
   body[10] = (uint8_t) source;
   body[11] = 0;
   write_be32(body + 12, binary_size);
   memcpy(body + 16, id->key, GX_SHADER_KEY_SIZE);
   memcpy(body + 16 + GX_SHADER_KEY_SIZE, binary, binary_size);
   const size_t covered = 16u + GX_SHADER_KEY_SIZE + binary_size;
   write_be32(body + covered, gx_crc32(body, covered));
   *written = size;
   return true;
}

/* Check one entry body (after its length field). */
static bool
entry_valid(const uint8_t *body, uint32_t length)
{
   if (length < GX_SHADER_STORE_ENTRY_OVERHEAD - 4u + GX_SHADER_KEY_SIZE ||
       read_be16(body + 8) != GX_SHADER_KEY_SIZE) {
      return false;
   }
   const uint32_t binary_size = read_be32(body + 12);
   if (binary_size == 0 || binary_size > GX_SHADER_STORE_MAX_BINARY ||
       length != 16u + GX_SHADER_KEY_SIZE + binary_size + 4u) {
      return false;
   }
   const size_t covered = length - 4u;
   if (gx_crc32(body, covered) != read_be32(body + covered)) {
      return false;
   }
   /* The hash must be the key's: catches a key that does not match. */
   return gx_shader_hash(body + 16, GX_SHADER_KEY_SIZE) == read_be64(body);
}

gx_shader_store_status
gx_shader_store_read(const uint8_t *data, size_t length, const gx_shader_store_info *current,
                     gx_shader_store_fn fn, void *user, gx_shader_store_stats *stats)
{
   gx_shader_store_stats local;
   if (!stats) {
      stats = &local;
   }
   memset(stats, 0, sizeof(*stats));
   if (!data || !current || length < GX_SHADER_STORE_HEADER_SIZE ||
       read_be32(data) != GX_SHADER_STORE_MAGIC ||
       read_be32(data + 4) != GX_SHADER_STORE_VERSION) {
      return GX_SHADER_STORE_BAD_HEADER;
   }
   if (read_be32(data + 8) != GX_SHADER_ID_VERSION) {
      return GX_SHADER_STORE_OTHER_ID;
   }
   const bool usable = read_be32(data + 12) == current->generator_version &&
                       memcmp(data + 16, current->compiler, GX_SHADER_STORE_TAG_SIZE) == 0;

   size_t offset = GX_SHADER_STORE_HEADER_SIZE;
   stats->valid_bytes = offset;
   while (offset < length) {
      if (length - offset < 4u) {
         return GX_SHADER_STORE_TRUNCATED;
      }
      const uint32_t entry_length = read_be32(data + offset);
      if (entry_length > length - offset - 4u) {
         /* A length beyond the data is a cut-short write, unless it is absurd. */
         return entry_length > GX_SHADER_STORE_MAX_BINARY + GX_SHADER_STORE_ENTRY_OVERHEAD +
                                  GX_SHADER_KEY_SIZE
                   ? GX_SHADER_STORE_CORRUPT
                   : GX_SHADER_STORE_TRUNCATED;
      }
      const uint8_t *body = data + offset + 4u;
      if (!entry_valid(body, entry_length)) {
         return GX_SHADER_STORE_CORRUPT;
      }

      gx_shader_store_record record;
      record.id.hash = read_be64(body);
      memcpy(record.id.key, body + 16, GX_SHADER_KEY_SIZE);
      record.source = body[10];
      record.binary_size = read_be32(body + 12);
      record.binary = body + 16 + GX_SHADER_KEY_SIZE;
      record.binary_usable = usable;
      offset += 4u + entry_length;
      stats->valid_bytes = offset;
      stats->entries++;
      if (usable) {
         stats->usable++;
      }
      if (fn && !fn(user, &record)) {
         break;
      }
   }
   return GX_SHADER_STORE_OK;
}
