/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Host tests for the NAND file (nand_image.c), above all: whenever the power
 * goes, what is there afterwards is a whole state, the old one or the new. */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE /* mkdtemp, on macOS */

#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nand_test_root.h"
#include "wii/nand_image.h"
#include "wii/sysconf.h"

#define BLOCK WII_NAND_IMAGE_BLOCK

static const wii_nand_attr s_attr = { 0x1000u, 1u, 3u, 1u, 0u, 0u };
static const uint8_t s_id[16] = "test NAND no. 1";

/* A card that keeps what was flushed. What was written since can be lost, or
 * be there in part, when the power goes. */
typedef struct card
{
   uint8_t *kept;
   uint8_t *seen; /* what reads return */
   bool *pending;
   uint32_t blocks;
   uint32_t forgets; /* blocks past `blocks` that take data but do not keep it */
   uint32_t writes;
   int32_t operations_left; /* until the power goes; -1: it stays */
} card;

static uint32_t s_random;

static uint32_t
next_random(void)
{
   /* Xorshift: also its low bits, which are used most here, do not repeat. */
   s_random ^= s_random << 13;
   s_random ^= s_random >> 17;
   s_random ^= s_random << 5;
   return s_random;
}

static card
new_card(uint32_t blocks)
{
   card made = { calloc(blocks, BLOCK), calloc(blocks, BLOCK), calloc(blocks, sizeof(bool)),
                 blocks, 0, 0, -1 };
   return made;
}

static void
free_card(card *card)
{
   free(card->kept);
   free(card->seen);
   free(card->pending);
}

static void
copy_card(card *to, const card *from)
{
   memcpy(to->kept, from->kept, (size_t) from->blocks * BLOCK);
   memcpy(to->seen, from->kept, (size_t) from->blocks * BLOCK);
   memset(to->pending, 0, from->blocks * sizeof(bool));
   to->writes = 0;
   to->operations_left = -1;
}

static bool
has_power(card *card)
{
   if (card->operations_left < 0) {
      return true;
   }
   if (card->operations_left == 0) {
      return false;
   }
   card->operations_left--;
   return true;
}

static bool
card_read(void *context, uint32_t block, uint32_t count, void *data)
{
   card *card = context;
   if (block >= card->blocks || count > card->blocks - block || card->operations_left == 0) {
      return false;
   }
   memcpy(data, card->seen + (size_t) block * BLOCK, (size_t) count * BLOCK);
   return true;
}

static bool
card_write(void *context, uint32_t block, const void *data)
{
   card *card = context;
   /* The write that loses power can still have reached the card in part. */
   const bool power = has_power(card);
   if (block >= card->blocks && block - card->blocks < card->forgets) {
      return power;
   }
   if (block >= card->blocks) {
      return false;
   }
   if (power || card->writes != UINT32_MAX) {
      memcpy(card->seen + (size_t) block * BLOCK, data, BLOCK);
      card->pending[block] = true;
      card->writes = power ? card->writes + 1u : UINT32_MAX;
   }
   return power;
}

static bool
card_flush(void *context)
{
   card *card = context;
   if (!has_power(card)) {
      return false;
   }
   for (uint32_t i = 0; i < card->blocks; i++) {
      if (card->pending[i]) {
         memcpy(card->kept + (size_t) i * BLOCK, card->seen + (size_t) i * BLOCK, BLOCK);
         card->pending[i] = false;
      }
   }
   return true;
}

/* Turn it on again: of each unconfirmed write all, none or some pieces. Cards
 * write whole sectors of 512 bytes; a header fits in one, so only smaller
 * pieces can leave half of it. */
static void
restart(card *card, uint32_t piece)
{
   for (uint32_t i = 0; i < card->blocks; i++) {
      if (!card->pending[i]) {
         continue;
      }
      const uint32_t choice = next_random() % 3u;
      for (uint32_t at = 0; at < BLOCK; at += piece) {
         if (choice == 0 || (choice == 1u && next_random() % 2u == 0)) {
            memcpy(card->kept + (size_t) i * BLOCK + at, card->seen + (size_t) i * BLOCK + at,
                   piece);
         }
      }
      card->pending[i] = false;
   }
   memcpy(card->seen, card->kept, (size_t) card->blocks * BLOCK);
   card->writes = 0;
   card->operations_left = -1;
}

static wii_nand_image_io
io_of(card *card)
{
   return (wii_nand_image_io) { card, card_read, card_write, card_flush };
}

static wii_nand_image *
open_card(card *card, wii_nand_image_report *report)
{
   const wii_nand_image_io io = io_of(card);
   return wii_nand_image_open(&io, report);
}

/* ---- What an image holds, as one number ---- */

typedef struct walk
{
   wii_nand_image *image;
   char path[128];
   uint32_t sum;
   bool damaged;
} walk;

static bool
visit(void *context, const char *name)
{
   walk *at = context;
   const size_t length = strlen(at->path);
   snprintf(at->path + length, sizeof(at->path) - length, "/%s", name);
   uint32_t node = 0;
   wii_nand_image_info info;
   memset(&info, 0, sizeof(info));
   if (wii_nand_image_find(at->image, at->path, &node) != WII_FS_OK ||
       wii_nand_image_info_of(at->image, node, &info) != WII_FS_OK) {
      at->damaged = true;
      return false;
   }
   uint32_t crc = wii_nand_image_crc(0, at->path, strlen(at->path));
   const uint32_t facts[5] = { info.directory, info.size, info.attr.owner_id, info.attr.group_id,
                               info.attr.owner_perm };
   crc = wii_nand_image_crc(crc, facts, sizeof(facts));
   if (info.directory) {
      wii_nand_image_list(at->image, node, visit, at);
   } else {
      uint8_t *data = malloc(info.size + 1u);
      if (wii_nand_image_read(at->image, node, 0, data, info.size) != (int32_t) info.size) {
         at->damaged = true;
      }
      crc = wii_nand_image_crc(crc, data, info.size);
      free(data);
   }
   at->sum += crc * 2654435761u; /* in any order */
   at->path[length] = '\0';
   return true;
}

/* 0 when something could not be read. */
static uint32_t
contents_of(wii_nand_image *image)
{
   walk at = { .image = image, .sum = 1u };
   wii_nand_image_list(image, 0, visit, &at);
   return at.damaged ? 0 : at.sum;
}

static int32_t
put_file(wii_nand_image *image, const char *path, uint32_t size, uint32_t seed)
{
   uint32_t node = 0;
   int32_t result = wii_nand_image_find(image, path, &node);
   if (result == WII_FS_ENOENT) {
      result = wii_nand_image_create(image, path, false, &s_attr, &node);
   }
   if (result != WII_FS_OK) {
      return result;
   }
   uint8_t *data = malloc(size + 1u);
   for (uint32_t i = 0; i < size; i++) {
      data[i] = (uint8_t) ((i * 31u + seed) ^ (i >> 8));
   }
   result = wii_nand_image_write(image, node, 0, data, size);
   free(data);
   return result < 0 ? result : WII_FS_OK;
}

static wii_nand_image *
new_image(card *card)
{
   const wii_nand_image_io io = io_of(card);
   WII_CHECK(wii_nand_image_format(&io, s_id) == WII_FS_OK);
   return open_card(card, NULL);
}

/* ---- Tests ---- */

WII_TEST(nand_image_crc_is_crc32c)
{
   /* RFC 3720 (iSCSI), appendix B.4. */
   uint8_t data[32];
   memset(data, 0, sizeof(data));
   WII_CHECK_U32(wii_nand_image_crc(0, data, 32), 0x8A9136AAu);
   memset(data, 0xFF, sizeof(data));
   WII_CHECK_U32(wii_nand_image_crc(0, data, 32), 0x62A8AB43u);
   for (unsigned i = 0; i < 32u; i++) {
      data[i] = (uint8_t) i;
   }
   WII_CHECK_U32(wii_nand_image_crc(0, data, 32), 0x46DD794Eu);
   WII_CHECK_U32(wii_nand_image_crc(wii_nand_image_crc(0, data, 7), data + 7, 25), 0x46DD794Eu);
}

WII_TEST(nand_image_keeps_files_and_attributes)
{
   card card = new_card(64);
   wii_nand_image *image = new_image(&card);
   uint32_t node = 0;
   WII_CHECK(wii_nand_image_create(image, "/title/x", true, &s_attr, NULL) == WII_FS_ENOENT);
   WII_CHECK(wii_nand_image_create(image, "/title", true, &s_attr, NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_image_create(image, "/title", true, &s_attr, NULL) == WII_FS_EEXIST);
   WII_CHECK(wii_nand_image_create(image, "/title/save.bin", false, &s_attr, &node) == WII_FS_OK);
   WII_CHECK(wii_nand_image_create(image, "/title/save.bin/x", false, &s_attr, NULL) ==
             WII_FS_EINVAL);
   WII_CHECK(wii_nand_image_create(image, "/title/save.bin/x/y", false, &s_attr, NULL) ==
             WII_FS_ENOENT);
   /* In pieces, over a block's end, then in the middle. */
   static uint8_t data[40000];
   static uint8_t back[40001];
   for (uint32_t i = 0; i < sizeof(data); i++) {
      data[i] = (uint8_t) (i * 7u);
   }
   card.writes = 0;
   for (uint32_t at = 0; at < sizeof(data); at += 1000u) {
      WII_CHECK(wii_nand_image_write(image, node, at, data + at, 1000) == 1000);
   }
   WII_CHECK_U32(card.writes, 2); /* 40 small ones; the third block is held */
   WII_CHECK(wii_nand_image_write(image, node, 16380, "abcdefgh", 8) == 8);
   memcpy(data + 16380, "abcdefgh", 8);
   WII_CHECK(wii_nand_image_write(image, node, 40001, "x", 1) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK);
   wii_nand_image_close(image);

   wii_nand_image_report report;
   image = open_card(&card, &report);
   WII_CHECK(image != NULL && !report.rolled_back && !report.header_damaged);
   WII_CHECK_U32((uint32_t) report.generation, 2);
   wii_nand_image_info info;
   WII_CHECK(wii_nand_image_find(image, "/title/save.bin", &node) == WII_FS_OK);
   WII_CHECK(wii_nand_image_info_of(image, node, &info) == WII_FS_OK);
   WII_CHECK(!info.directory && info.size == sizeof(data));
   WII_CHECK(info.attr.owner_id == 0x1000u && info.attr.group_id == 1u &&
             info.attr.owner_perm == 3u && info.attr.group_perm == 1u);
   WII_CHECK(wii_nand_image_read(image, node, 0, back, sizeof(back)) == 40000);
   WII_CHECK(memcmp(back, data, sizeof(data)) == 0);
   WII_CHECK(wii_nand_image_read(image, node, 16000, back, 1000) == 1000);
   WII_CHECK(memcmp(back, data + 16000, 1000) == 0);
   WII_CHECK(wii_nand_image_read(image, node, 40000, back, 1) == 0);
   /* Empty it, then make it longer: nothing old shows. */
   WII_CHECK(wii_nand_image_truncate(image, node) == WII_FS_OK);
   WII_CHECK(wii_nand_image_write(image, node, 0, "a", 1) == 1);
   WII_CHECK(wii_nand_image_read(image, node, 0, back, 10) == 1);
   wii_nand_image_close(image);
   free_card(&card);
}

WII_TEST(nand_image_renames_and_removes)
{
   card card = new_card(64);
   wii_nand_image *image = new_image(&card);
   wii_nand_image_create(image, "/a", true, &s_attr, NULL);
   wii_nand_image_create(image, "/a/b", true, &s_attr, NULL);
   wii_nand_image_create(image, "/c", true, &s_attr, NULL);
   put_file(image, "/a/b/one", 20000, 1);
   put_file(image, "/c/two", 100, 2);
   uint32_t node;
   uint32_t used;
   uint32_t available;
   WII_CHECK(wii_nand_image_rename(image, "/a", "/a/b/a") == WII_FS_EINVAL);
   WII_CHECK(wii_nand_image_rename(image, "/a/b", "/a") == WII_FS_EINVAL);
   WII_CHECK(wii_nand_image_rename(image, "/a/b", "/c/two") == WII_FS_EINVAL);
   WII_CHECK(wii_nand_image_rename(image, "/a/x", "/c/x") == WII_FS_ENOENT);
   WII_CHECK(wii_nand_image_rename(image, "/a/b", "/c") == WII_FS_OK); /* replaces it */
   WII_CHECK(wii_nand_image_find(image, "/c/one", &node) == WII_FS_OK);
   WII_CHECK(wii_nand_image_find(image, "/c/two", &node) == WII_FS_ENOENT);
   WII_CHECK(wii_nand_image_find(image, "/a/b", &node) == WII_FS_ENOENT);
   WII_CHECK(wii_nand_image_remove(image, "/") == WII_FS_EINVAL);
   WII_CHECK(wii_nand_image_remove(image, "/c") == WII_FS_OK);
   WII_CHECK(wii_nand_image_remove(image, "/c") == WII_FS_ENOENT);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK);
   wii_nand_image_usage(image, &used, &available);
   WII_CHECK_U32(used, 2); /* the table and the nodes */

   /* Not deeper than IOS allows, also by moving. */
   wii_nand_image_create(image, "/1", true, &s_attr, NULL);
   wii_nand_image_create(image, "/1/2", true, &s_attr, NULL);
   wii_nand_image_create(image, "/1/2/3", true, &s_attr, NULL);
   wii_nand_image_create(image, "/a/2", true, &s_attr, NULL);
   wii_nand_image_create(image, "/a/2/3", true, &s_attr, NULL);
   wii_nand_image_create(image, "/a/2/3/4", true, &s_attr, NULL);
   wii_nand_image_create(image, "/a/2/3/4/5", true, &s_attr, NULL);
   wii_nand_image_create(image, "/a/2/3/4/5/6", true, &s_attr, NULL);
   WII_CHECK(wii_nand_image_rename(image, "/1", "/a/2/3/4/5/6/1") == WII_FS_ETOOMANYPATHCOMP);
   WII_CHECK(wii_nand_image_rename(image, "/1", "/a/2/3/4/5/1") == WII_FS_OK);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK);
   wii_nand_image_close(image);
   image = open_card(&card, NULL);
   WII_CHECK(image && wii_nand_image_find(image, "/a/2/3/4/5/1/2/3", &node) == WII_FS_OK);
   wii_nand_image_close(image);
   free_card(&card);
}

WII_TEST(nand_image_rollback_forgets_changes)
{
   card card = new_card(64);
   wii_nand_image *image = new_image(&card);
   put_file(image, "/save", 50000, 1);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK);
   const uint32_t before = contents_of(image);
   put_file(image, "/save", 60000, 2);
   put_file(image, "/more", 100, 3);
   WII_CHECK(contents_of(image) != before);
   WII_CHECK(wii_nand_image_rollback(image) == WII_FS_OK);
   WII_CHECK_U32(contents_of(image), before);
   put_file(image, "/more", 100, 3);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK);
   wii_nand_image_close(image);
   free_card(&card);
}

/* Over 2040 blocks a file needs lists of lists. */
WII_TEST(nand_image_holds_a_large_file)
{
   const uint32_t size = 2100u * BLOCK + 5u;
   card card = new_card(4400);
   wii_nand_image *image = new_image(&card);
   WII_CHECK(put_file(image, "/big", size, 1) == WII_FS_OK);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK);
   wii_nand_image_close(image);
   image = open_card(&card, NULL);
   const uint32_t before = contents_of(image);
   WII_CHECK(before != 0);
   uint32_t node;
   uint32_t used;
   uint32_t available;
   wii_nand_image_usage(image, &used, &available);
   WII_CHECK_U32(used, 2101u + 3u + 2u);
   wii_nand_image_find(image, "/big", &node);
   card.writes = 0;
   WII_CHECK(wii_nand_image_write(image, node, 2050u * BLOCK, "x", 1) == 1);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK);
   WII_CHECK_U32(card.writes, 1u + 3u + 2u + 1u); /* not the 2100 others */
   WII_CHECK(contents_of(image) != before);
   wii_nand_image_truncate(image, node);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK);
   wii_nand_image_close(image);
   image = open_card(&card, NULL);
   wii_nand_image_usage(image, &used, &available);
   WII_CHECK_U32(used, 2);
   wii_nand_image_close(image);
   free_card(&card);
}

/* A change to several places, as installing one title over another is. */
static bool
change(wii_nand_image *image)
{
   return put_file(image, "/title/save", 3u * BLOCK + 10u, 99) == WII_FS_OK &&
          wii_nand_image_remove(image, "/title/old") == WII_FS_OK &&
          wii_nand_image_create(image, "/title/new", true, &s_attr, NULL) == WII_FS_OK &&
          put_file(image, "/title/new/app", 5u * BLOCK, 7) == WII_FS_OK &&
          put_file(image, "/title/new/tmd", 500, 8) == WII_FS_OK &&
          wii_nand_image_rename(image, "/title/new/tmd", "/title/tmd") == WII_FS_OK &&
          wii_nand_image_commit(image) == WII_FS_OK;
}

WII_TEST(nand_image_is_whole_wherever_the_power_goes)
{
   card base = new_card(64);
   card card = new_card(64);
   wii_nand_image *image = new_image(&base);
   wii_nand_image_create(image, "/title", true, &s_attr, NULL);
   wii_nand_image_create(image, "/title/old", true, &s_attr, NULL);
   put_file(image, "/title/old/app", 4u * BLOCK, 1);
   put_file(image, "/title/save", 2u * BLOCK, 2);
   put_file(image, "/title/tmd", 300, 3);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK);
   const uint32_t before = contents_of(image);
   wii_nand_image_close(image);
   copy_card(&card, &base);
   image = open_card(&card, NULL);
   WII_CHECK(change(image));
   const uint32_t after = contents_of(image);
   wii_nand_image_close(image);
   WII_CHECK(before != 0 && after != 0 && before != after);

   s_random = 1;
   unsigned old_states = 0;
   unsigned new_states = 0;
   unsigned torn = 0;
   bool finished = false;
   for (int32_t cut = 1; !finished && cut < 200; cut++) {
      for (unsigned round = 0; round < 25u; round++) {
         copy_card(&card, &base);
         image = open_card(&card, NULL);
         card.operations_left = cut;
         finished = change(image);
         wii_nand_image_close(image);
         restart(&card, round % 2u == 0 ? 512u : 32u);
         wii_nand_image_report report;
         image = open_card(&card, &report);
         if (!image) {
            WII_CHECK(image != NULL);
            break;
         }
         const uint32_t found = contents_of(image);
         WII_CHECK(found == before || found == after);
         WII_CHECK(!finished || found == after);
         WII_CHECK(!report.rolled_back); /* a change that never was is no damage */
         WII_CHECK(!finished || !report.header_damaged);
         torn += report.header_damaged;
         old_states += found == before;
         new_states += found == after;
         /* And it can be used. */
         WII_CHECK(put_file(image, "/later", 100, 5) == WII_FS_OK);
         WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK);
         WII_CHECK(wii_nand_image_check(image, NULL) == 0);
         wii_nand_image_close(image);
         image = open_card(&card, &report);
         WII_CHECK(image && !report.rolled_back && contents_of(image) != found);
         wii_nand_image_close(image);
      }
   }
   WII_CHECK(finished);
   WII_CHECK(old_states > 100u);
   WII_CHECK(new_states > 0);
   WII_CHECK(torn > 0);
   free_card(&base);
   free_card(&card);
}

/* Damage any block: what is opened is right, or the damage is reported. */
WII_TEST(nand_image_never_returns_damaged_data)
{
   card base = new_card(40);
   card card = new_card(40);
   wii_nand_image *image = new_image(&base);
   put_file(image, "/a", 3u * BLOCK, 1);
   wii_nand_image_commit(image);
   const uint32_t before = contents_of(image);
   put_file(image, "/a", 2u * BLOCK, 2);
   put_file(image, "/b", 10, 3);
   wii_nand_image_commit(image);
   const uint32_t after = contents_of(image);
   wii_nand_image_close(image);

   unsigned rolled_back = 0;
   unsigned headers = 0;
   unsigned went_back = 0;
   unsigned reported = 0;
   s_random = 7;
   for (uint32_t block = 0; block < 40u; block++) {
      copy_card(&card, &base);
      const size_t at = (size_t) block * BLOCK + next_random() % BLOCK;
      card.seen[at] ^= (uint8_t) (1u << (next_random() % 8u));
      card.kept[at] = card.seen[at];
      wii_nand_image_report report;
      image = open_card(&card, &report);
      WII_CHECK(image != NULL);
      if (!image) {
         continue;
      }
      const uint32_t found = contents_of(image);
      WII_CHECK(found == 0 || found == after ||
                (found == before && (report.rolled_back || report.header_damaged)));
      uint32_t node = 0;
      WII_CHECK((found == 0) == (wii_nand_image_check(image, &node) == 1));
      rolled_back += report.rolled_back;
      headers += report.header_damaged;
      went_back += found == before;
      reported += found == 0;
      wii_nand_image_close(image);
   }
   WII_CHECK_U32(rolled_back, 3); /* the table, the nodes and the list of /a */
   WII_CHECK_U32(headers, 2);
   WII_CHECK_U32(went_back, 4); /* those three, and the newest header */
   WII_CHECK_U32(reported, 4);    /* the data of /a and /b in the newest state */
   free_card(&base);
   free_card(&card);
}

/* The state to go back to stays whole while the next change is being written. */
WII_TEST(nand_image_keeps_the_state_before_during_a_change)
{
   card card = new_card(60);
   wii_nand_image *image = new_image(&card);
   put_file(image, "/a", 5u * BLOCK, 1);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK); /* header 1 */
   const uint32_t before = contents_of(image);
   put_file(image, "/a", 5u * BLOCK, 2);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK); /* header 0 */
   put_file(image, "/b", 12u * BLOCK, 3);
   put_file(image, "/a", 5u * BLOCK, 4);
   wii_nand_image_close(image); /* never committed */
   card.seen[100] ^= 1u; /* and the newest header is damaged */
   wii_nand_image_report report;
   image = open_card(&card, &report);
   WII_CHECK(image != NULL && report.header_damaged);
   if (image) {
      WII_CHECK_U32(contents_of(image), before);
   }
   wii_nand_image_close(image);
   free_card(&card);
}

/* A block that is whole but from another time, as from a lost write. */
WII_TEST(nand_image_notices_an_old_block)
{
   card card = new_card(40);
   wii_nand_image *image = new_image(&card);
   uint32_t node;
   put_file(image, "/a", 10, 1);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK);
   uint8_t *old = malloc((size_t) card.blocks * BLOCK);
   memcpy(old, card.seen, (size_t) card.blocks * BLOCK);
   for (uint32_t i = 0; i < 6u; i++) {
      put_file(image, "/a", 10, 10u + i);
      WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK);
   }
   wii_nand_image_close(image);
   memcpy(card.seen + 2u * BLOCK, old + 2u * BLOCK, (size_t) (card.blocks - 2u) * BLOCK);
   image = open_card(&card, NULL);
   if (image) { /* only if every block it reads is the right one */
      uint8_t byte;
      WII_CHECK(wii_nand_image_find(image, "/a", &node) == WII_FS_OK);
      WII_CHECK(wii_nand_image_read(image, node, 0, &byte, 1) == WII_FS_ECORRUPT);
   }
   wii_nand_image_close(image);
   free(old);
   free_card(&card);
}

/* A card that says it wrote, and did not: the header stays as it was. */
static bool
forgetful_write(void *context, uint32_t block, const void *data)
{
   return block == 7u ? true : card_write(context, block, data);
}

WII_TEST(nand_image_does_not_commit_what_does_not_read_back)
{
   card card = new_card(40);
   wii_nand_image *image = new_image(&card);
   put_file(image, "/a", 100, 1);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK);
   const uint32_t before = contents_of(image);
   wii_nand_image_close(image);
   wii_nand_image_io io = io_of(&card);
   io.write = forgetful_write;
   image = wii_nand_image_open(&io, NULL);
   put_file(image, "/a", 8u * BLOCK, 2);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_ECORRUPT);
   WII_CHECK(put_file(image, "/a", 1, 1) != WII_FS_OK);
   WII_CHECK(wii_nand_image_rollback(image) == WII_FS_OK);
   WII_CHECK_U32(contents_of(image), before);
   wii_nand_image_close(image);
   free_card(&card);
}

WII_TEST(nand_image_full_is_an_error_and_not_damage)
{
   /* Half a gigabyte that is never read: the card does not keep it. */
   card card = new_card(100);
   card.forgets = WII_NAND_IMAGE_MAX_BLOCKS - 100u;
   wii_nand_image *image = new_image(&card);
   put_file(image, "/save", 1000, 1);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK);
   const uint32_t before = contents_of(image);
   int32_t result = WII_FS_OK;
   char path[16];
   for (unsigned i = 0; i < 40u && result == WII_FS_OK; i++) {
      snprintf(path, sizeof(path), "/f%u", i);
      result = put_file(image, path, 16u << 20, i);
   }
   WII_CHECK(result == WII_FS_ENOSPC);
   uint32_t used;
   uint32_t available;
   wii_nand_image_usage(image, &used, &available);
   WII_CHECK_U32(available, 0);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_ENOSPC); /* no room for the lists */
   WII_CHECK(wii_nand_image_rollback(image) == WII_FS_OK);
   WII_CHECK_U32(contents_of(image), before);
   WII_CHECK(put_file(image, "/f", 1000, 1) == WII_FS_OK);
   WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK);
   wii_nand_image_close(image);
   free_card(&card);
}

WII_TEST(nand_image_refuses_what_is_not_one)
{
   card card = new_card(8);
   WII_CHECK(open_card(&card, NULL) == NULL);
   memset(card.seen, 0xA5, 8u * BLOCK);
   WII_CHECK(open_card(&card, NULL) == NULL);
   /* Formatting leaves nothing of what was there. */
   wii_nand_image *image = new_image(&card);
   uint32_t used;
   uint32_t available;
   wii_nand_image_usage(image, &used, &available);
   WII_CHECK_U32(used, 2);
   wii_nand_image_close(image);
   free_card(&card);
}

/* Many random changes, against the same in plain memory. */
WII_TEST(nand_image_matches_a_plain_model)
{
   enum { FILES = 12, MOST = 60000 };
   static uint8_t model[FILES][MOST];
   static uint8_t saved[FILES][MOST];
   int32_t size[FILES];
   int32_t saved_size[FILES];
   static uint8_t data[MOST];
   card card = new_card(400);
   wii_nand_image *image = new_image(&card);
   for (unsigned i = 0; i < FILES; i++) {
      size[i] = saved_size[i] = -1;
   }
   s_random = 42;
   for (unsigned step = 0; step < 4000u; step++) {
      const unsigned file = next_random() % FILES;
      char path[16];
      snprintf(path, sizeof(path), "/file%u", file);
      uint32_t node = 0;
      const unsigned action = next_random() % 16u;
      if (action < 9u) {
         if (size[file] < 0) {
            WII_CHECK(wii_nand_image_create(image, path, false, &s_attr, NULL) == WII_FS_OK);
            size[file] = 0;
         }
         WII_CHECK(wii_nand_image_find(image, path, &node) == WII_FS_OK);
         const uint32_t at = next_random() % ((uint32_t) size[file] + 1u);
         uint32_t count = next_random() % (action < 3u ? 30000u : 200u);
         count = at + count > MOST ? MOST - at : count;
         for (uint32_t i = 0; i < count; i++) {
            data[i] = (uint8_t) next_random();
         }
         WII_CHECK(wii_nand_image_write(image, node, at, data, count) == (int32_t) count);
         memcpy(model[file] + at, data, count);
         if (at + count > (uint32_t) size[file]) {
            size[file] = (int32_t) (at + count);
         }
      } else if (action < 11u) {
         WII_CHECK(wii_nand_image_remove(image, path) ==
                   (size[file] < 0 ? WII_FS_ENOENT : WII_FS_OK));
         size[file] = -1;
      } else if (action == 11u && size[file] >= 0) {
         WII_CHECK(wii_nand_image_find(image, path, &node) == WII_FS_OK);
         WII_CHECK(wii_nand_image_truncate(image, node) == WII_FS_OK);
         size[file] = 0;
      } else if (action == 12u) {
         WII_CHECK(wii_nand_image_rollback(image) == WII_FS_OK);
         memcpy(model, saved, sizeof(model));
         memcpy(size, saved_size, sizeof(size));
      } else if (action > 12u) {
         WII_CHECK(wii_nand_image_commit(image) == WII_FS_OK);
         memcpy(saved, model, sizeof(model));
         memcpy(saved_size, size, sizeof(size));
         if (action == 15u) {
            wii_nand_image_close(image);
            wii_nand_image_report report;
            image = open_card(&card, &report);
            WII_CHECK(image != NULL && !report.rolled_back);
            if (!image) {
               break;
            }
         }
      }
      const unsigned look = next_random() % FILES;
      snprintf(path, sizeof(path), "/file%u", look);
      const int32_t found = wii_nand_image_find(image, path, &node);
      WII_CHECK(found == (size[look] < 0 ? WII_FS_ENOENT : WII_FS_OK));
      if (found == WII_FS_OK) {
         WII_CHECK(wii_nand_image_read(image, node, 0, data, MOST) == size[look]);
         WII_CHECK(memcmp(data, model[look], (size_t) size[look]) == 0);
      }
   }
   wii_nand_image_close(image);
   free_card(&card);
}

/* ---- As the NAND that IOS uses ---- */

typedef struct pair
{
   nand_test_root root; /* of the folder; the file is beside it */
   char file[NAND_TEST_PATH_MAX];
   wii_nand nands[2]; /* a folder and a file */
} pair;

static void
open_pair(pair *pair)
{
   nand_test_root_create(&pair->root);
   snprintf(pair->file, sizeof(pair->file), "%s.bin", pair->root.path);
   WII_CHECK(wii_nand_init(&pair->nands[0], pair->root.path));
   WII_CHECK(wii_nand_open_image(&pair->nands[1], pair->file, true, NULL));
}

static void
close_pair(pair *pair)
{
   wii_nand_close_all(&pair->nands[0]);
   wii_nand_close_all(&pair->nands[1]);
   nand_test_root_destroy(&pair->root);
   WII_CHECK(remove(pair->file) == 0);
}

static bool
same_contents(wii_nand *a, wii_nand *b, const char *path)
{
   static char names[2][9][4096];
   uint32_t counts[2] = { 0, 0 };
   unsigned depth = 0;
   for (const char *at = path; *at; at++) {
      depth += *at == '/' && at[1] != '\0';
   }
   memset(names[0][depth], 0, sizeof(names[0][depth]));
   memset(names[1][depth], 0, sizeof(names[1][depth]));
   const int32_t listed[2] = {
      wii_nand_read_dir(a, path, names[0][depth], sizeof(names[0][depth]), 1000, &counts[0]),
      wii_nand_read_dir(b, path, names[1][depth], sizeof(names[1][depth]), 1000, &counts[1])
   };
   if (listed[0] != listed[1] || counts[0] != counts[1] ||
       memcmp(names[0][depth], names[1][depth], sizeof(names[0][depth])) != 0) {
      return false;
   }
   const char *name = names[0][depth];
   for (uint32_t i = 0; i < counts[0]; i++, name += strlen(name) + 1u) {
      char child[WII_NAND_PATH_MAX];
      const int length =
         snprintf(child, sizeof(child), "%s/%s", path[1] == '\0' ? "" : path, name);
      if (length < 0 || (size_t) length >= sizeof(child)) {
         return false;
      }
      int files[2];
      const int32_t opened[2] = { wii_nand_open(a, child, WII_NAND_MODE_READ, &files[0]),
                                  wii_nand_open(b, child, WII_NAND_MODE_READ, &files[1]) };
      if (opened[0] != opened[1]) {
         return false;
      }
      if (opened[0] != WII_FS_OK) {
         if (!same_contents(a, b, child)) {
            return false;
         }
         continue;
      }
      static uint8_t data[2][200000];
      const int32_t sizes[2] = { wii_nand_read(a, files[0], data[0], sizeof(data[0])),
                                 wii_nand_read(b, files[1], data[1], sizeof(data[1])) };
      wii_nand_close(a, files[0]);
      wii_nand_close(b, files[1]);
      if (sizes[0] < 0 || sizes[0] != sizes[1] ||
          memcmp(data[0], data[1], (size_t) sizes[0]) != 0) {
         return false;
      }
   }
   return true;
}

/* A path of one to three parts out of a few names, so that they often meet. */
static void
random_path(char *path)
{
   static const char *const names[] = { "a", "b", "save.bin", "tmp" };
   path[0] = '\0';
   for (uint32_t i = 1u + next_random() % 3u; i > 0; i--) {
      strcat(strcat(path, "/"), names[next_random() % 4u]);
   }
}

WII_TEST(nand_in_a_file_answers_like_one_in_a_folder)
{
   static pair pair;
   static uint8_t data[2][40000];
   int handles[4] = { -1, -1, -1, -1 };
   int others[4] = { -1, -1, -1, -1 };
   open_pair(&pair);
   wii_nand *a = &pair.nands[0];
   wii_nand *b = &pair.nands[1];
   s_random = 99;
   unsigned good = 0;
   for (unsigned step = 0; step < 6000u; step++) {
      char path[WII_NAND_PATH_MAX];
      char to[WII_NAND_PATH_MAX];
      random_path(path);
      random_path(to);
      const unsigned slot = next_random() % 4u;
      int32_t result[2] = { 0, 0 };
      uint32_t found[2][2] = { { 0, 0 }, { 0, 0 } };
      wii_nand_attr attr[2];
      memset(attr, 0, sizeof(attr));
      const unsigned action = next_random() % 14u;
      switch (action) {
      case 0:
      case 1:
         result[0] = wii_nand_create_dir(a, path, &s_attr);
         result[1] = wii_nand_create_dir(b, path, &s_attr);
         break;
      case 2:
      case 3:
         result[0] = wii_nand_create_file(a, path, NULL);
         result[1] = wii_nand_create_file(b, path, NULL);
         break;
      case 4:
         if (next_random() % 8u != 0) { /* seldom, so that things pile up */
            break;
         }
         /* What reading an open file gives after it was removed differs: a
          * host keeps it. So nothing is open then. */
         for (unsigned i = 0; i < 4u; i++) {
            wii_nand_close(a, handles[i]);
            wii_nand_close(b, others[i]);
            handles[i] = others[i] = -1;
         }
         if (next_random() % 2u == 0) {
            result[0] = wii_nand_delete(a, path);
            result[1] = wii_nand_delete(b, path);
         } else {
            result[0] = wii_nand_rename(a, path, to);
            result[1] = wii_nand_rename(b, path, to);
         }
         break;
      case 5:
         result[0] = wii_nand_get_attr(a, path, &attr[0]);
         result[1] = wii_nand_get_attr(b, path, &attr[1]);
         break;
      case 6:
         result[0] = wii_nand_get_usage(a, path, &found[0][0], &found[0][1]);
         result[1] = wii_nand_get_usage(b, path, &found[1][0], &found[1][1]);
         break;
      case 7:
      case 8:
         if (handles[slot] < 0) {
            const uint32_t mode = next_random() % 4u;
            result[0] = wii_nand_open(a, path, mode, &handles[slot]);
            result[1] = wii_nand_open(b, path, mode, &others[slot]);
         } else {
            result[0] = wii_nand_close(a, handles[slot]);
            result[1] = wii_nand_close(b, others[slot]);
            handles[slot] = others[slot] = -1;
         }
         break;
      case 9:
      case 10: {
         const uint32_t size = next_random() % (action == 9u ? 100u : sizeof(data[0]));
         for (uint32_t i = 0; i < size; i++) {
            data[0][i] = (uint8_t) next_random();
         }
         result[0] = wii_nand_write(a, handles[slot], data[0], size);
         result[1] = wii_nand_write(b, others[slot], data[0], size);
         break;
      }
      case 11: {
         const uint32_t size = next_random() % sizeof(data[0]);
         memset(data, 0, sizeof(data));
         result[0] = wii_nand_read(a, handles[slot], data[0], size);
         result[1] = wii_nand_read(b, others[slot], data[1], size);
         WII_CHECK(memcmp(data[0], data[1], sizeof(data[0])) == 0);
         break;
      }
      case 12: {
         const int32_t offset = (int32_t) (next_random() % 60000u) - 20000;
         const uint32_t whence = next_random() % 4u;
         result[0] = wii_nand_seek(a, handles[slot], offset, whence);
         result[1] = wii_nand_seek(b, others[slot], offset, whence);
         break;
      }
      default:
         result[0] = wii_nand_file_stats(a, handles[slot], &found[0][0], &found[0][1]);
         result[1] = wii_nand_file_stats(b, others[slot], &found[1][0], &found[1][1]);
         break;
      }
      WII_CHECK_U32((uint32_t) result[1], (uint32_t) result[0]);
      WII_CHECK(memcmp(found[0], found[1], sizeof(found[0])) == 0);
      WII_CHECK(memcmp(&attr[0], &attr[1], sizeof(attr[0])) == 0);
      good += result[0] >= 0;
      if (step % 200u == 0) {
         WII_CHECK(same_contents(a, b, "/"));
      }
   }
   WII_CHECK(good > 1000u);
   wii_nand_close_all(b);
   WII_CHECK(b->sync_error == WII_FS_OK);
   WII_CHECK(wii_nand_open_image(b, pair.file, false, NULL));
   WII_CHECK(same_contents(a, b, "/"));
   close_pair(&pair);
}

WII_TEST(nand_file_gets_settings_and_a_remote)
{
   static pair pair;
   static const uint8_t address[6] = { 1, 2, 3, 4, 5, 6 };
   open_pair(&pair);
   for (unsigned i = 0; i < 2u; i++) {
      WII_CHECK(wii_nand_install_defaults(&pair.nands[i], NULL) == WII_FS_OK);
      WII_CHECK(wii_nand_register_remote(&pair.nands[i], 0, address) == WII_FS_OK);
      WII_CHECK(wii_nand_register_remote(&pair.nands[i], 0, address) == WII_FS_OK);
   }
   WII_CHECK(same_contents(&pair.nands[0], &pair.nands[1], "/"));
   close_pair(&pair);
}

static void
copy_host(const char *from, const char *to)
{
   static uint8_t data[0x100000];
   FILE *file = fopen(from, "rb");
   WII_CHECK(file != NULL);
   const size_t size = file ? fread(data, 1, sizeof(data), file) : 0;
   if (file) {
      fclose(file);
   }
   WII_CHECK(size < sizeof(data) && nand_test_write_host(to, data, size));
}

WII_TEST(nand_file_keeps_a_save_when_it_is_closed)
{
   static pair pair;
   open_pair(&pair);
   wii_nand *nand = &pair.nands[1];
   int file;
   WII_CHECK(wii_nand_create_file(nand, "/save", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_open(nand, "/save", WII_NAND_MODE_WRITE, &file) == WII_FS_OK);
   WII_CHECK(wii_nand_write(nand, file, "first", 5) == 5);
   wii_nand now;
   char copy[NAND_TEST_PATH_MAX + 8]; /* as after the power went */
   snprintf(copy, sizeof(copy), "%s.copy", pair.file);
   WII_CHECK(!wii_nand_open_image(&now, pair.file, false, NULL)); /* one at a time */
   copy_host(pair.file, copy);
   uint32_t size = 9;
   int seen;
   WII_CHECK(wii_nand_open_image(&now, copy, false, NULL));
   WII_CHECK(wii_nand_open(&now, "/save", WII_NAND_MODE_READ, &seen) == WII_FS_ENOENT);
   wii_nand_close_all(&now);
   WII_CHECK(wii_nand_close(nand, file) == WII_FS_OK);
   copy_host(pair.file, copy);
   WII_CHECK(wii_nand_open_image(&now, copy, false, NULL));
   WII_CHECK(wii_nand_open(&now, "/save", WII_NAND_MODE_READ, &seen) == WII_FS_OK);
   WII_CHECK(wii_nand_file_stats(&now, seen, &size, &(uint32_t) { 0 }) == WII_FS_OK && size == 5u);
   wii_nand_close_all(&now);
   WII_CHECK(remove(copy) == 0);

   /* An open file that is removed is gone, whoever gets its place. */
   WII_CHECK(wii_nand_open(nand, "/save", 3, &file) == WII_FS_OK);
   WII_CHECK(wii_nand_delete(nand, "/save") == WII_FS_OK);
   WII_CHECK(wii_nand_create_file(nand, "/other", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_write(nand, file, "x", 1) == WII_FS_EINVAL);
   WII_CHECK(wii_nand_close(nand, file) == WII_FS_OK);

   /* Closed, it touches nothing: not the host's own files either. */
   wii_nand_close_all(nand);
   WII_CHECK(wii_nand_create_file(nand, "/other2", NULL) != WII_FS_OK);
   WII_CHECK(wii_nand_open(nand, "/etc/hosts", WII_NAND_MODE_READ, &file) != WII_FS_OK);
   close_pair(&pair);
}

/* Stops after some calls, or never. */
static bool
count_calls(void *ctx, uint32_t clusters)
{
   (void) clusters;
   unsigned *left = ctx;
   return *left == 0 || --*left != 0;
}

WII_TEST(nand_copies_a_folder_into_a_file)
{
   static pair pair;
   open_pair(&pair);
   wii_nand *folder = &pair.nands[0];
   wii_nand *image = &pair.nands[1];
   WII_CHECK(wii_nand_install_defaults(folder, NULL) == WII_FS_OK);
   int file;
   static uint8_t data[150000];
   for (uint32_t i = 0; i < sizeof(data); i++) {
      data[i] = (uint8_t) (i * 13u);
   }
   WII_CHECK(wii_nand_create_file(folder, "/title/00000001/big", &s_attr) == WII_FS_OK);
   WII_CHECK(wii_nand_open(folder, "/title/00000001/big", 2, &file) == WII_FS_OK);
   WII_CHECK(wii_nand_write(folder, file, data, sizeof(data)) == (int32_t) sizeof(data));
   wii_nand_close(folder, file);
   unsigned calls = 100;
   WII_CHECK(wii_nand_copy(folder, image, count_calls, &calls) == WII_FS_OK);
   WII_CHECK(calls < 98u);
   WII_CHECK(same_contents(folder, image, "/"));
   WII_CHECK(wii_nand_copy(folder, image, NULL, NULL) == WII_FS_OK); /* again, over it */
   /* What macOS leaves on a card is no part of it. */
   char path[NAND_TEST_PATH_MAX];
   snprintf(path, sizeof(path), "%s/title/._big", pair.root.path);
   WII_CHECK(nand_test_write_host(path, "x", 1));
   WII_CHECK(wii_nand_copy(folder, image, NULL, NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_open(image, "/title/._big", 1, &file) == WII_FS_ENOENT);
   WII_CHECK(remove(path) == 0);
   wii_nand_close_all(image);
   WII_CHECK(wii_nand_open_image(image, pair.file, false, NULL));
   WII_CHECK(same_contents(folder, image, "/"));
   close_pair(&pair);
}

WII_TEST(nand_moves_from_the_folder_to_the_file)
{
   static wii_nand nand;
   static wii_nand moved;
   nand_test_root root;
   char file[NAND_TEST_PATH_MAX];
   char beside[NAND_TEST_PATH_MAX + 8];
   nand_test_root_create(&root);
   snprintf(file, sizeof(file), "%s.bin", root.path);
   snprintf(beside, sizeof(beside), "%s.new", file);

   /* Nothing yet: a new file. The empty folder does not count. */
   WII_CHECK(wii_nand_open_store(&nand, file, root.path) == WII_NAND_STORE_NEW);
   wii_nand_close_all(&nand);
   WII_CHECK(wii_nand_open_store(&nand, file, root.path) == WII_NAND_STORE_FILE);
   /* Open already: that does not make it a damaged one. */
   WII_CHECK(wii_nand_open_store(&moved, file, root.path) == WII_NAND_STORE_BUSY);
   wii_nand_close_all(&nand);
   WII_CHECK(remove(file) == 0);

   /* The folder counts as long as there is no file. */
   WII_CHECK(wii_nand_init(&nand, root.path));
   WII_CHECK(wii_nand_install_defaults(&nand, NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_create_file(&nand, "/tmp/left", NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_open_store(&moved, file, root.path) == WII_NAND_STORE_FOLDER);
   wii_nand_close_all(&moved);
   uint32_t size;
   unsigned calls = 1; /* stopped at once */
   WII_CHECK(wii_nand_move_in(file, root.path, count_calls, &calls) == WII_FS_EACCESS);
   WII_CHECK(!nand_test_host_size(file, &size) && !nand_test_host_size(beside, &size));

   WII_CHECK(wii_nand_move_in(file, root.path, NULL, NULL) == WII_FS_OK);
   WII_CHECK(!nand_test_host_size(beside, &size));
   WII_CHECK(wii_nand_move_in(file, root.path, NULL, NULL) == WII_FS_EEXIST);
   WII_CHECK(wii_nand_open_store(&moved, file, root.path) == WII_NAND_STORE_FILE);
   WII_CHECK(same_contents(&nand, &moved, "/"));
   size_t length = 0;
   uint8_t *settings = wii_nand_load(&moved, "/shared2/sys/SYSCONF", &length);
   WII_CHECK(settings != NULL && length == 0x4000u);
   free(settings);
   WII_CHECK(wii_nand_load(&moved, "/shared2/sys", &length) == NULL);

   /* /tmp is empty after a start. */
   WII_CHECK(wii_nand_install_defaults(&moved, NULL) == WII_FS_OK);
   WII_CHECK(wii_nand_list_dir(&moved, "/tmp", 0, NULL, NULL, &size) == WII_FS_OK && size == 0);
   wii_nand_close_all(&moved);

   /* A file that is no NAND is not replaced, nor is the old folder used. */
   WII_CHECK(nand_test_write_host(file, "broken", 6));
   WII_CHECK(wii_nand_open_store(&moved, file, root.path) == WII_NAND_STORE_DAMAGED);
   WII_CHECK(nand_test_host_size(file, &size) && size == 6u);
   WII_CHECK(remove(file) == 0);
   wii_nand_close_all(&nand);
   nand_test_root_destroy(&root);
}
