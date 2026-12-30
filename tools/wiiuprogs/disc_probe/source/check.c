/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Follow a Wii disc from its header to the hash table of its game: header,
 * partition table, partition header, TMD, table. The TMD has the SHA-1 of the
 * table, and neither is encrypted, so a match proves the data without a key.
 *
 * Layout: docs/disc-images.md, "The disc inside".
 */

#include "check.h"

#include <string.h>

#include <mbedtls/sha1.h>

#define WII_MAGIC 0x5D1C9EA3u
#define GROUPS 0x40000u
#define GROUP_COUNT 4u
#define ENTRIES_MAX 16u
#define HEADER_SIZE 0x2C0u
#define TABLE_SIZE 0x18000u
#define TMD_HASH 0x1F4u /* Of the first content, a disc's only one. */

static uint32_t
be32(const uint8_t *p)
{
   return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
}

/* Offsets on the disc are kept divided by four. */
static uint64_t
offset_at(const uint8_t *p)
{
   return (uint64_t) be32(p) << 2;
}

static uint64_t
find_game(check_read read, void *context, check_report report)
{
   uint8_t groups[GROUP_COUNT * 8u];
   uint64_t game = 0;
   if (!read(context, GROUPS, groups, sizeof(groups))) {
      report("   partition table: not readable");
      return 0;
   }
   for (unsigned g = 0; g < GROUP_COUNT; g++) {
      uint8_t entries[ENTRIES_MAX * 8u];
      uint32_t count = be32(groups + g * 8u);
      if (count == 0) {
         continue;
      }
      count = count < ENTRIES_MAX ? count : ENTRIES_MAX;
      if (!read(context, offset_at(groups + g * 8u + 4u), entries, count * 8u)) {
         report("   partition group %u: not readable", g);
         continue;
      }
      for (uint32_t i = 0; i < count; i++) {
         const uint64_t offset = offset_at(entries + i * 8u);
         const uint32_t type = be32(entries + i * 8u + 4u);
         report("   partition at %u MB, type %u", (unsigned) (offset >> 20), (unsigned) type);
         if (type == 0 && game == 0) {
            game = offset;
         }
      }
   }
   return game;
}

check_result
check_disc(check_read read, void *context, uint8_t *buffer, check_report report)
{
   check_result result = { 0 };
   uint8_t header[HEADER_SIZE];
   if (!read(context, 0, header, sizeof(header))) {
      report("   header: not readable");
      return result;
   }
   if (be32(header + 0x18) != WII_MAGIC) {
      bool blank = true;
      for (unsigned i = 1; i < sizeof(header); i++) {
         blank = blank && header[i] == header[0];
      }
      report("   header: no Wii magic%s", blank ? ", all bytes the same" : "");
      report("   starts %08X %08X %08X %08X", (unsigned) be32(header), (unsigned) be32(header + 4),
             (unsigned) be32(header + 8), (unsigned) be32(header + 12));
      return result;
   }
   result.is_wii_disc = true;
   report("   header: a Wii disc, %.6s", (const char *) header);

   const uint64_t game = find_game(read, context, report);
   if (game == 0) {
      report("   no game partition found");
      return result;
   }
   if (!read(context, game, header, sizeof(header))) {
      report("   game partition: not readable");
      return result;
   }
   const uint64_t tmd = game + offset_at(header + 0x2A8);
   const uint64_t table = game + offset_at(header + 0x2B4);
   result.data = game + offset_at(header + 0x2B8);
   result.data_size = offset_at(header + 0x2BC);
   report("   game data: %u MB", (unsigned) (result.data_size >> 20));

   uint8_t expected[20];
   uint8_t sha1[20];
   if (!read(context, tmd + TMD_HASH, expected, sizeof(expected)) ||
       !read(context, table, buffer, TABLE_SIZE)) {
      report("   hash table: not readable");
      return result;
   }
   mbedtls_sha1_ret(buffer, TABLE_SIZE, sha1);
   result.table_matches = memcmp(sha1, expected, sizeof(sha1)) == 0;
   report("   hash table: %s", result.table_matches ? "matches its TMD" : "WRONG");
   return result;
}
