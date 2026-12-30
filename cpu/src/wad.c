/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/wad.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wii/crypto.h"
#include "wii/nand_image.h"

/* The header, and how the parts are placed. */
#define WAD_HEADER 0x20u
#define WAD_ALIGN 0x40u
#define WAD_CHANNEL 0x4973u /* "Is" */
#define WAD_BOOT2 0x6962u   /* "ib": not a channel */

#define TICKET_SIZE 0x2A4u
#define TICKET_KEY 0x1BFu
#define TICKET_TITLE 0x1DCu
#define TICKET_KEY_INDEX 0x1F1u

#define TMD_TITLE 0x18Cu
#define TMD_VERSION 0x1DCu
#define TMD_COUNT 0x1DEu
#define TMD_CONTENTS 0x1E4u
#define TMD_ENTRY 0x24u
#define TMD_SHARED 0x8000u

/* No title has more contents than IOS allows, or parts of these sizes. */
#define MOST_CONTENTS 512u
#define MOST_TICKET 0x10000u
#define MOST_BANNER (16u << 20)

#define CHUNK 0x40000u
#define MAP_ENTRY 28u

typedef struct content
{
   uint32_t id;
   uint16_t index;
   bool shared;
   uint32_t size;
   const uint8_t *hash;
} content;

static uint32_t
be16(const uint8_t *p)
{
   return (uint32_t) p[0] << 8 | p[1];
}

static uint32_t
be32(const uint8_t *p)
{
   return be16(p) << 16 | be16(p + 2);
}

static uint64_t
be64(const uint8_t *p)
{
   return (uint64_t) be32(p) << 32 | be32(p + 4);
}

static uint64_t
aligned(uint64_t value, uint32_t to)
{
   return (value + to - 1u) / to * to;
}

const char *
wii_wad_result_text(wii_wad_result result)
{
   switch (result) {
   case WII_WAD_OK:
      return "installed";
   case WII_WAD_NOT_A_WAD:
      return "not a WAD, or not all of it is there";
   case WII_WAD_NOT_CHANNEL:
      return "not a channel, but a part of the Wii's system";
   case WII_WAD_NO_KEY:
      return "the console's keys are not available";
   case WII_WAD_MISMATCH:
      return "damaged, or made for another key";
   case WII_WAD_NO_SPACE:
      return "the Wii's NAND is too full";
   case WII_WAD_READ_ERROR:
      return "the WAD could not be read";
   case WII_WAD_WRITE_ERROR:
      return "the Wii's NAND could not be written; is the SD card full?";
   case WII_WAD_NAND_ERROR:
      return "the Wii's NAND could not be opened";
   case WII_WAD_NO_MEMORY:
      return "not enough memory";
   case WII_WAD_STOPPED:
   default:
      return "stopped, and nothing was changed";
   }
}

static content
content_at(const wii_wad *wad, uint32_t number)
{
   const uint8_t *entry = wad->tmd + TMD_CONTENTS + number * TMD_ENTRY;
   return (content) { be32(entry), (uint16_t) be16(entry + 4),
                      (be16(entry + 6) & TMD_SHARED) != 0, be32(entry + 12), entry + 16 };
}

/* ---- Reading a WAD ---------------------------------------------------- */

/* The lists make sense, and all contents are in the file. */
static bool
check_contents(wii_wad *wad, uint32_t size)
{
   uint64_t at = wad->data;
   uint64_t bytes = 0;
   for (uint32_t i = 0; i < wad->count; i++) {
      const content now = content_at(wad, i);
      if (be32(wad->tmd + TMD_CONTENTS + i * TMD_ENTRY + 8u) != 0) { /* over 4 GB */
         return false;
      }
      for (uint32_t j = 0; j < i; j++) {
         const content other = content_at(wad, j);
         if (other.id == now.id || other.index == now.index) {
            return false;
         }
      }
      if (at + aligned(now.size, 16) > size) {
         return false;
      }
      at = aligned(at + aligned(now.size, 16), WAD_ALIGN);
      bytes += now.size;
   }
   wad->bytes = (uint32_t) bytes;
   return bytes <= size;
}

wii_wad_result
wii_wad_open(wii_wad *wad, wii_wad_read_fn read, void *context, uint32_t size)
{
   uint8_t header[WAD_HEADER];
   memset(wad, 0, sizeof(*wad));
   wad->read = read;
   wad->context = context;
   if (size < sizeof(header)) {
      return WII_WAD_NOT_A_WAD;
   }
   if (!read(context, 0, header, sizeof(header))) {
      return WII_WAD_READ_ERROR;
   }
   const uint32_t kind = be16(header + 4);
   if (be32(header) != WAD_HEADER || (kind != WAD_CHANNEL && kind != WAD_BOOT2)) {
      return WII_WAD_NOT_A_WAD;
   }
   wad->ticket_size = be32(header + 0x10);
   wad->tmd_size = be32(header + 0x14);
   if (wad->ticket_size < TICKET_SIZE || wad->ticket_size > MOST_TICKET ||
       wad->tmd_size < TMD_CONTENTS ||
       wad->tmd_size > TMD_CONTENTS + MOST_CONTENTS * TMD_ENTRY + 0x1000u) {
      return WII_WAD_NOT_A_WAD;
   }
   const uint64_t ticket = aligned(WAD_ALIGN + (uint64_t) be32(header + 8), WAD_ALIGN);
   const uint64_t tmd = aligned(ticket + wad->ticket_size, WAD_ALIGN);
   const uint64_t data = aligned(tmd + wad->tmd_size, WAD_ALIGN);
   if (data > size) {
      return WII_WAD_NOT_A_WAD;
   }
   wad->data = (uint32_t) data;
   wad->ticket = malloc(wad->ticket_size);
   wad->tmd = malloc(wad->tmd_size);
   if (!wad->ticket || !wad->tmd) {
      return WII_WAD_NO_MEMORY;
   }
   if (!read(context, (uint32_t) ticket, wad->ticket, wad->ticket_size) ||
       !read(context, (uint32_t) tmd, wad->tmd, wad->tmd_size)) {
      return WII_WAD_READ_ERROR;
   }
   wad->title = be64(wad->tmd + TMD_TITLE);
   wad->version = (uint16_t) be16(wad->tmd + TMD_VERSION);
   wad->count = (uint16_t) be16(wad->tmd + TMD_COUNT);
   if (be64(wad->ticket + TICKET_TITLE) != wad->title || wad->count == 0 ||
       wad->count > MOST_CONTENTS || TMD_CONTENTS + wad->count * TMD_ENTRY > wad->tmd_size ||
       !check_contents(wad, size)) {
      return WII_WAD_NOT_A_WAD;
   }
   /* 00010001: channels from the shop, and homebrew's. 00010005: what they
    * bought later. */
   const uint32_t group = (uint32_t) (wad->title >> 32);
   return group == 0x00010001u || group == 0x00010005u ? WII_WAD_OK : WII_WAD_NOT_CHANNEL;
}

void
wii_wad_close(wii_wad *wad)
{
   free(wad->ticket);
   free(wad->tmd);
   wad->ticket = NULL;
   wad->tmd = NULL;
}

/* ---- Keys and contents ------------------------------------------------ */

/* Ready to decrypt a content from its start. */
static void
start_content(const wii_wad *wad, const uint8_t key[16], uint16_t index, wii_aes_cbc *aes)
{
   uint8_t iv[16] = { 0 };
   uint8_t title_key[16];
   memcpy(iv, wad->ticket + TICKET_TITLE, 8);
   memcpy(title_key, wad->ticket + TICKET_KEY, 16);
   wii_aes_cbc_start(aes, key, iv);
   wii_aes_cbc_decrypt(aes, title_key, sizeof(title_key));
   memset(iv, 0, sizeof(iv));
   iv[0] = (uint8_t) (index >> 8);
   iv[1] = (uint8_t) index;
   wii_aes_cbc_start(aes, title_key, iv);
   wii_wipe(title_key, sizeof(title_key));
}

/* The content with index 0, and where it is. */
static bool
find_banner(const wii_wad *wad, content *found, uint32_t *offset)
{
   uint64_t at = wad->data;
   for (uint32_t i = 0; i < wad->count; i++) {
      *found = content_at(wad, i);
      if (found->index == 0) {
         *offset = (uint32_t) at;
         return true;
      }
      at = aligned(at + aligned(found->size, 16), WAD_ALIGN);
   }
   return false;
}

wii_wad_result
wii_wad_read_head(const wii_wad *wad, const uint8_t key[16], uint8_t *head)
{
   uint8_t data[(WII_TITLE_BANNER_HEAD + 15u) & ~15u];
   content banner;
   uint32_t offset;
   if (!find_banner(wad, &banner, &offset) || banner.size < sizeof(data)) {
      return WII_WAD_NOT_A_WAD;
   }
   if (!wad->read(wad->context, offset, data, sizeof(data))) {
      return WII_WAD_READ_ERROR;
   }
   wii_aes_cbc aes;
   start_content(wad, key, 0, &aes);
   wii_aes_cbc_decrypt(&aes, data, sizeof(data));
   wii_wipe(&aes, sizeof(aes));
   memcpy(head, data, WII_TITLE_BANNER_HEAD);
   return WII_WAD_OK;
}

uint8_t *
wii_wad_read_banner(const wii_wad *wad, const uint8_t key[16], size_t *size)
{
   content banner;
   uint32_t offset;
   if (!find_banner(wad, &banner, &offset) || banner.size == 0 || banner.size > MOST_BANNER) {
      return NULL;
   }
   const uint32_t stored = (uint32_t) aligned(banner.size, 16);
   uint8_t *data = malloc(stored);
   uint8_t hash[20];
   if (!data || !wad->read(wad->context, offset, data, stored)) {
      free(data);
      return NULL;
   }
   wii_aes_cbc aes;
   start_content(wad, key, 0, &aes);
   wii_aes_cbc_decrypt(&aes, data, stored);
   wii_wipe(&aes, sizeof(aes));
   wii_sha1 sha1;
   wii_sha1_start(&sha1);
   wii_sha1_add(&sha1, data, banner.size);
   wii_sha1_finish(&sha1, hash);
   if (memcmp(hash, banner.hash, sizeof(hash)) != 0) {
      free(data);
      return NULL;
   }
   *size = banner.size;
   return data;
}

/* ---- Installing ------------------------------------------------------- */

typedef struct install
{
   const wii_wad *wad;
   const uint8_t *key;
   wii_nand *nand;
   wii_wad_progress_fn progress;
   void *context;
   uint32_t done;
   uint8_t *chunk;
   uint8_t *map; /* /shared1/content.map, with room for the new entries */
   size_t map_size;
   bool map_changed;
} install;

static wii_wad_result
nand_result(int32_t result)
{
   return result >= 0 ? WII_WAD_OK
          : result == WII_FS_ENOSPC || result == WII_FS_EFSTFULL ? WII_WAD_NO_SPACE
                                                                 : WII_WAD_WRITE_ERROR;
}

static void
title_folder(uint64_t title, char *path, size_t size)
{
   snprintf(path, size, "/title/%08x/%08x", (unsigned) (title >> 32),
            (unsigned) (uint32_t) title);
}

/* Create the folders of @p path, all of it a folder. */
static wii_wad_result
make_folders(wii_nand *nand, const char *path)
{
   char part[WII_NAND_PATH_MAX];
   for (size_t i = 1;; i++) {
      if (path[i] != '/' && path[i] != '\0') {
         continue;
      }
      snprintf(part, sizeof(part), "%.*s", (int) i, path);
      const int32_t result = wii_nand_create_dir(nand, part, NULL);
      if (result != WII_FS_OK && result != WII_FS_EEXIST) {
         return nand_result(result);
      }
      if (path[i] == '\0') {
         return WII_WAD_OK;
      }
   }
}

/* A new, empty file in place of any old one. */
static wii_wad_result
create_file(wii_nand *nand, const char *path, int *file)
{
   int32_t result = wii_nand_delete(nand, path);
   if (result == WII_FS_OK || result == WII_FS_ENOENT) {
      result = wii_nand_create_file(nand, path, NULL);
   }
   if (result == WII_FS_OK) {
      result = wii_nand_open(nand, path, WII_NAND_MODE_WRITE, file);
   }
   return nand_result(result);
}

static wii_wad_result
write_part(wii_nand *nand, int file, const uint8_t *data, uint32_t size)
{
   const int32_t written = wii_nand_write(nand, file, data, size);
   return written >= 0 && written != (int32_t) size ? WII_WAD_NO_SPACE : nand_result(written);
}

static wii_wad_result
write_file(wii_nand *nand, const char *path, const uint8_t *data, uint32_t size)
{
   int file;
   wii_wad_result result = create_file(nand, path, &file);
   if (result != WII_WAD_OK) {
      return result;
   }
   result = write_part(nand, file, data, size);
   (void) wii_nand_close(nand, file);
   return result;
}

/* Decrypt one content into a file, or only check it without a path. */
static wii_wad_result
install_content(install *job, const content *now, uint32_t offset, const char *path)
{
   const wii_wad *wad = job->wad;
   int file = -1;
   wii_wad_result result = path ? create_file(job->nand, path, &file) : WII_WAD_OK;
   if (result != WII_WAD_OK) {
      return result;
   }
   wii_aes_cbc aes;
   wii_sha1 sha1;
   uint8_t hash[20];
   start_content(wad, job->key, now->index, &aes);
   wii_sha1_start(&sha1);
   for (uint32_t at = 0; at < now->size && result == WII_WAD_OK;) {
      const uint32_t left = now->size - at;
      const uint32_t want = left < CHUNK ? left : CHUNK;
      const uint32_t stored = (uint32_t) aligned(want, 16);
      if (!wad->read(wad->context, offset + at, job->chunk, stored)) {
         result = WII_WAD_READ_ERROR;
         break;
      }
      wii_aes_cbc_decrypt(&aes, job->chunk, stored);
      wii_sha1_add(&sha1, job->chunk, want);
      if (path) {
         result = write_part(job->nand, file, job->chunk, want);
      }
      at += want;
      job->done += want;
      if (result == WII_WAD_OK && job->progress &&
          !job->progress(job->context, job->done, wad->bytes)) {
         result = WII_WAD_STOPPED;
      }
   }
   wii_wipe(&aes, sizeof(aes));
   wii_sha1_finish(&sha1, hash);
   if (path) {
      (void) wii_nand_close(job->nand, file);
   }
   if (result == WII_WAD_OK && memcmp(hash, now->hash, sizeof(hash)) != 0) {
      result = WII_WAD_MISMATCH;
   }
   return result;
}

wii_wad_result
wii_wad_find_key(const wii_wad *wad, const uint8_t otp[WII_OTP_SIZE], uint8_t key[16])
{
   /* In the order of the ticket's number: normal, Korean, Wii mode. */
   static const uint16_t places[] = { 0x014, 0x348, 0x0D0 };
   const unsigned count = sizeof(places) / sizeof(places[0]);
   /* The smallest content is enough. */
   content smallest = { .size = 0 };
   uint32_t offset = 0;
   uint64_t at = wad->data;
   for (uint32_t i = 0; i < wad->count; i++) {
      const content now = content_at(wad, i);
      if (now.size > 0 && (smallest.size == 0 || now.size < smallest.size)) {
         smallest = now;
         offset = (uint32_t) at;
      }
      at = aligned(at + aligned(now.size, 16), WAD_ALIGN);
   }
   install job = { .wad = wad, .key = key, .chunk = malloc(CHUNK) };
   if (!job.chunk) {
      return WII_WAD_NO_MEMORY;
   }
   const uint8_t named = wad->ticket[TICKET_KEY_INDEX];
   const unsigned first = named < count ? named : 0u;
   wii_wad_result result = WII_WAD_NO_KEY;
   for (unsigned i = 0; i < count && result != WII_WAD_OK; i++) {
      const uint8_t *found = otp + places[(first + i) % count];
      bool blank = true;
      for (unsigned n = 1; n < 16u; n++) {
         blank = blank && found[n] == found[0];
      }
      if (!blank) {
         memcpy(key, found, 16);
         result = install_content(&job, &smallest, offset, NULL);
         if (result == WII_WAD_READ_ERROR) {
            break;
         }
      }
   }
   free(job.chunk);
   return result;
}

/* The map of shared contents: for each, its name and its hash. */
static wii_wad_result
read_map(install *job)
{
   size_t size = 0;
   uint8_t *old = wii_nand_load(job->nand, "/shared1/content.map", &size);
   job->map_size = size / MAP_ENTRY * MAP_ENTRY;
   job->map = malloc(job->map_size + (size_t) job->wad->count * MAP_ENTRY);
   if (job->map && old) {
      memcpy(job->map, old, job->map_size);
   }
   free(old);
   return job->map ? WII_WAD_OK : WII_WAD_NO_MEMORY;
}

/* Titles use the same shared content: it is installed once. */
static wii_wad_result
install_shared(install *job, const content *now, uint32_t offset)
{
   uint32_t next = 0;
   for (size_t at = 0; at < job->map_size; at += MAP_ENTRY) {
      if (memcmp(job->map + at + 8u, now->hash, 20) == 0) {
         return install_content(job, now, offset, NULL);
      }
      char digits[9] = { 0 };
      memcpy(digits, job->map + at, 8);
      const uint32_t name = (uint32_t) strtoul(digits, NULL, 16);
      next = name >= next ? name + 1u : next;
   }
   char name[9];
   char path[WII_NAND_PATH_MAX];
   snprintf(name, sizeof(name), "%08x", (unsigned) next);
   snprintf(path, sizeof(path), "/shared1/%s.app", name);
   memcpy(job->map + job->map_size, name, 8);
   memcpy(job->map + job->map_size + 8u, now->hash, 20);
   job->map_size += MAP_ENTRY;
   job->map_changed = true;
   return install_content(job, now, offset, path);
}

/* A quick answer for a title that cannot fit. The old one's place is not free
 * before this change is permanent. */
static bool
has_room(const install *job)
{
   uint32_t used;
   uint32_t available;
   uint32_t needed = 8; /* ticket, TMD, map */
   for (uint32_t i = 0; i < job->wad->count; i++) {
      needed += (uint32_t) (aligned(content_at(job->wad, i).size, WII_NAND_CLUSTER_SIZE) /
                            WII_NAND_CLUSTER_SIZE);
   }
   wii_nand_image_usage(job->nand->image, &used, &available);
   return needed <= available;
}

static wii_wad_result
install_all(install *job)
{
   const wii_wad *wad = job->wad;
   char title[WII_NAND_PATH_MAX - 24u];
   char path[WII_NAND_PATH_MAX];
   title_folder(wad->title, title, sizeof(title));
   wii_wad_result result = has_room(job) ? read_map(job) : WII_WAD_NO_SPACE;
   if (result != WII_WAD_OK) {
      return result;
   }
   /* An older version goes, but not its saves in data. */
   snprintf(path, sizeof(path), "%s/content", title);
   const int32_t removed = wii_nand_delete(job->nand, path);
   if (removed != WII_FS_OK && removed != WII_FS_ENOENT) {
      return nand_result(removed);
   }
   result = make_folders(job->nand, path);
   if (result == WII_WAD_OK) {
      snprintf(path, sizeof(path), "%s/data", title);
      result = make_folders(job->nand, path);
   }
   if (result == WII_WAD_OK) {
      result = make_folders(job->nand, "/shared1");
   }
   uint64_t offset = wad->data;
   for (uint32_t i = 0; i < wad->count && result == WII_WAD_OK; i++) {
      const content now = content_at(wad, i);
      if (now.shared) {
         result = install_shared(job, &now, (uint32_t) offset);
      } else {
         snprintf(path, sizeof(path), "%s/content/%08x.app", title, (unsigned) now.id);
         result = install_content(job, &now, (uint32_t) offset, path);
      }
      offset = aligned(offset + aligned(now.size, 16), WAD_ALIGN);
   }
   if (result == WII_WAD_OK && job->map_changed) {
      result = write_file(job->nand, "/shared1/content.map", job->map, (uint32_t) job->map_size);
   }
   if (result == WII_WAD_OK) {
      snprintf(path, sizeof(path), "%s/content/title.tmd", title);
      result = write_file(job->nand, path, wad->tmd, wad->tmd_size);
   }
   if (result == WII_WAD_OK) {
      snprintf(path, sizeof(path), "/ticket/%08x", (unsigned) (wad->title >> 32));
      result = make_folders(job->nand, path);
   }
   if (result == WII_WAD_OK) {
      snprintf(path, sizeof(path), "/ticket/%08x/%08x.tik", (unsigned) (wad->title >> 32),
               (unsigned) (uint32_t) wad->title);
      result = write_file(job->nand, path, wad->ticket, wad->ticket_size);
   }
   return result;
}

bool
wii_wad_installed_version(wii_nand *nand, uint64_t title, uint16_t *version)
{
   char folder[WII_NAND_PATH_MAX - 24u];
   char path[WII_NAND_PATH_MAX];
   size_t size = 0;
   title_folder(title, folder, sizeof(folder));
   snprintf(path, sizeof(path), "%s/content/title.tmd", folder);
   uint8_t *tmd = wii_nand_load(nand, path, &size);
   const bool found = tmd && size >= TMD_CONTENTS;
   if (found) {
      *version = (uint16_t) be16(tmd + TMD_VERSION);
   }
   free(tmd);
   return found;
}

wii_wad_result
wii_wad_install(const wii_wad *wad, const uint8_t key[16], wii_nand *nand,
                wii_wad_progress_fn progress, void *context)
{
   if (wii_nand_begin(nand) != WII_FS_OK) {
      return WII_WAD_WRITE_ERROR;
   }
   install job = { .wad = wad, .key = key, .nand = nand, .progress = progress,
                   .context = context, .chunk = malloc(CHUNK) };
   wii_wad_result result = job.chunk ? install_all(&job) : WII_WAD_NO_MEMORY;
   free(job.chunk);
   free(job.map);
   const int32_t ended = wii_nand_end(nand, result == WII_WAD_OK);
   return result == WII_WAD_OK ? nand_result(ended) : result;
}
