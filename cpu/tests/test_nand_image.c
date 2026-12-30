/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Host tests for the NAND file (nand_image.c), above all: whenever the power
 * goes, what is there afterwards is a whole state, the old one or the new. */
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wii/nand_image.h"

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
