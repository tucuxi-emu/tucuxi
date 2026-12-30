/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file disc.c
 * @brief Disc images: ISO and WBFS files, and the partitions in them.
 */

/* fseeko, for images over 2 GB, and strcasecmp. */
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include "wii/disc.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <sys/types.h>

#define WII_MAGIC 0x5D1C9EA3u
#define HEADER_SIZE 0x80u
#define GROUPS_OFFSET 0x40000u
#define REGION_OFFSET 0x4E000u
#define GROUPS 4u
/* More than any disc has; a list longer than this is noise. */
#define MAX_PARTITIONS 64u

/* WBFS: the disc's header is copied to the container's second sector, and its
 * map follows. */
#define WBFS_HEADER_SIZE 0x200u
#define WBFS_DISC_HEADER 0x100u
/* The map covers two layers of 143,432 sectors of 32 KiB. */
#define WBFS_DISC_SIZE (143432ull * 2u * 0x8000u)

#define PARTITION_HEADER 0x2C0u
#define TICKET_KEY 0x1BFu
#define TICKET_TITLE 0x1DCu
#define TICKET_KEY_INDEX 0x1F1u
#define TMD_IOS 0x184u
#define TMD_TITLE 0x18Cu
#define TMD_CONTENTS 0x1E4u
/* The largest a TMD can be: 512 contents. */
#define TMD_MAX 0x49E4u

#define CLUSTER 0x8000u
#define HASHES 0x400u
#define HASHED_DATA (CLUSTER - HASHES)
/* Where a cluster's data has its first block: in the encrypted hashes. */
#define DATA_IV 0x3D0u
/* The Wii U reads straight into memory with this alignment. */
#define ALIGNMENT 0x40u
/* Clusters read at a time. */
#define WINDOW 8u

static uint16_t
be16(const uint8_t *p)
{
   return (uint16_t) ((unsigned) p[0] << 8 | p[1]);
}

static uint32_t
be32(const uint8_t *p)
{
   return (uint32_t) be16(p) << 16 | be16(p + 2);
}

static uint64_t
be64(const uint8_t *p)
{
   return (uint64_t) be32(p) << 32 | be32(p + 4);
}

const char *
wii_disc_result_text(wii_disc_result result)
{
   switch (result) {
   case WII_DISC_OK:
      return "ready";
   case WII_DISC_MISSING:
      return "the file cannot be opened";
   case WII_DISC_NOT_A_DISC:
      return "not a Wii disc in an ISO or WBFS file";
   case WII_DISC_INCOMPLETE:
      return "part of the image is missing";
   case WII_DISC_NO_PARTITION:
      return "there is no game on the disc";
   case WII_DISC_NO_KEY:
      return "the console's keys are needed";
   case WII_DISC_WRONG_KEY:
      return "the keys do not fit, or the image is damaged";
   case WII_DISC_NO_MEMORY:
      return "not enough memory";
   case WII_DISC_BAD_LOADER:
      return "the disc's loader did not finish";
   }
   return "unknown";
}

/* ---- Files ------------------------------------------------------------ */

static bool
ends_with(const char *name, const char *end)
{
   const size_t length = strlen(name);
   const size_t tail = strlen(end);
   return length > tail && strcasecmp(name + length - tail, end) == 0;
}

bool
wii_disc_is_image_name(const char *name)
{
   if (!name || name[0] == '.') {
      return false;
   }
   if (ends_with(name, ".wbfs")) {
      return true;
   }
   if (!ends_with(name, ".iso")) {
      return false;
   }
   /* Of game.partN.iso only the first is the image. */
   const size_t length = strlen(name);
   const char *part = length > 10u ? name + length - 10u : NULL;
   return !part || strncasecmp(part, ".part", 5) != 0 || part[5] == '0' ||
          part[5] < '0' || part[5] > '9';
}

/* The name of part n (1-9) of the image. Its last character, or the digit of
 * ".part0.", is the number. */
static char *
part_name(const char *path, unsigned n)
{
   const size_t length = strlen(path);
   char *name = malloc(length + 2u);
   if (!name) {
      return NULL;
   }
   memcpy(name, path, length + 1u);
   if (ends_with(path, ".wbfs")) {
      name[length - 1u] = (char) ('0' + n);
   } else if (ends_with(path, ".part0.iso")) {
      name[length - 5u] = (char) ('0' + n);
   } else {
      name[length] = (char) ('0' + n);
      name[length + 1u] = '\0';
   }
   return name;
}

static bool
add_part(wii_disc *disc, const char *path)
{
   FILE *file = fopen(path, "rb");
   if (!file) {
      return false;
   }
   /* Reads are large, or few: a buffer would only be one more copy. */
   setvbuf(file, NULL, _IONBF, 0);
   off_t size = -1;
   if (fseeko(file, 0, SEEK_END) == 0) {
      size = ftello(file);
   }
   if (size <= 0) {
      fclose(file);
      return false;
   }
   const uint64_t before = disc->parts ? disc->end[disc->parts - 1u] : 0u;
   disc->part[disc->parts] = file;
   disc->end[disc->parts] = before + (uint64_t) size;
   disc->parts++;
   return true;
}

/* Read the container: the parts one after the other. */
static bool
read_container(const wii_disc *disc, uint64_t offset, uint8_t *data, size_t size)
{
   uint64_t start = 0;
   for (unsigned i = 0; i < disc->parts && size > 0; i++) {
      const uint64_t end = disc->end[i];
      if (offset < end) {
         const uint64_t left = end - offset;
         const size_t now = size < left ? size : (size_t) left;
         if (fseeko(disc->part[i], (off_t) (offset - start), SEEK_SET) != 0 ||
             fread(data, 1, now, disc->part[i]) != now) {
            return false;
         }
         data += now;
         offset += now;
         size -= now;
      }
      start = end;
   }
   return size == 0;
}

/* ---- Containers ------------------------------------------------------- */

static wii_disc_result
read_wbfs_map(wii_disc *disc, const uint8_t *header)
{
   const uint64_t container = disc->end[disc->parts - 1u];
   const unsigned sector_shift = header[8];
   const unsigned block_shift = header[9];
   if (sector_shift < 9u || sector_shift > 16u || block_shift < 15u || block_shift > 30u ||
       header[12] == 0) {
      return WII_DISC_NOT_A_DISC;
   }
   const uint64_t map = (1ull << sector_shift) + WBFS_DISC_HEADER;
   const uint32_t count =
      (uint32_t) ((WBFS_DISC_SIZE + (1ull << block_shift) - 1u) >> block_shift);
   uint8_t *raw = malloc(count * 2u);
   disc->blocks = malloc(count * sizeof(disc->blocks[0]));
   if (!raw || !disc->blocks) {
      free(raw);
      return WII_DISC_NO_MEMORY;
   }
   bool complete = read_container(disc, map, raw, count * 2u);
   for (uint32_t i = 0; complete && i < count; i++) {
      disc->blocks[i] = be16(raw + i * 2u);
      if (disc->blocks[i] != 0) {
         /* The last block may be cut to what it uses, but not left out. */
         complete = ((uint64_t) disc->blocks[i] << block_shift) < container;
         if (((uint64_t) i << block_shift) >= WII_DISC_SINGLE_LAYER) {
            disc->two_layers = true;
         }
      }
   }
   free(raw);
   disc->block_shift = block_shift;
   disc->block_count = count;
   disc->size = disc->two_layers ? WII_DISC_DUAL_LAYER : WII_DISC_SINGLE_LAYER;
   return complete ? WII_DISC_OK : WII_DISC_INCOMPLETE;
}

wii_disc_result
wii_disc_open(wii_disc *disc, const char *path)
{
   memset(disc, 0, sizeof(*disc));
   if (!path || !path[0] || !add_part(disc, path)) {
      return WII_DISC_MISSING;
   }
   for (unsigned n = 1; n < WII_DISC_PARTS; n++) {
      char *name = part_name(path, n);
      const bool more = name && add_part(disc, name);
      free(name);
      if (!more) {
         break;
      }
   }
   disc->size = disc->end[disc->parts - 1u];
   disc->two_layers = disc->size > WII_DISC_SINGLE_LAYER;
   uint8_t header[WBFS_HEADER_SIZE];
   if (disc->size < sizeof(header) || !read_container(disc, 0, header, sizeof(header)) ||
       memcmp(header, "WBFS", 4) != 0) {
      return WII_DISC_OK;
   }
   return read_wbfs_map(disc, header);
}

void
wii_disc_close(wii_disc *disc)
{
   if (!disc) {
      return;
   }
   for (unsigned i = 0; i < disc->parts; i++) {
      fclose(disc->part[i]);
   }
   free(disc->blocks);
   memset(disc, 0, sizeof(*disc));
}

bool
wii_disc_read(const wii_disc *disc, uint64_t offset, void *data, size_t size)
{
   if (!disc || disc->parts == 0 || (!data && size != 0) || offset > disc->size ||
       size > disc->size - offset) {
      return false;
   }
   if (!disc->blocks) {
      return read_container(disc, offset, data, size);
   }
   const uint64_t container = disc->end[disc->parts - 1u];
   uint8_t *out = data;
   while (size > 0) {
      const uint64_t block = offset >> disc->block_shift;
      const uint64_t within = offset & ((1ull << disc->block_shift) - 1u);
      const uint64_t left = (1ull << disc->block_shift) - within;
      const size_t now = size < left ? size : (size_t) left;
      const uint32_t place = block < disc->block_count ? disc->blocks[block] : 0u;
      size_t stored = 0;
      if (place != 0) {
         const uint64_t at = ((uint64_t) place << disc->block_shift) + within;
         const uint64_t there = at < container ? container - at : 0u;
         stored = now < there ? now : (size_t) there;
         if (!read_container(disc, at, out, stored)) {
            return false;
         }
      }
      memset(out + stored, 0, now - stored);
      out += now;
      offset += now;
      size -= now;
   }
   return true;
}

/* ---- The disc --------------------------------------------------------- */

wii_disc_result
wii_disc_read_info(const wii_disc *disc, wii_disc_info *info)
{
   uint8_t header[HEADER_SIZE];
   uint8_t groups[GROUPS * 8u];
   uint8_t region[4];
   memset(info, 0, sizeof(*info));
   if (!wii_disc_read(disc, 0, header, sizeof(header)) || be32(header + 0x18) != WII_MAGIC) {
      return WII_DISC_NOT_A_DISC;
   }
   memcpy(info->id, header, 6);
   info->number = header[6];
   info->version = header[7];
   memcpy(info->name, header + 0x20, sizeof(info->name) - 1u);
   if (!wii_disc_read(disc, 0x20 + 0x40, header, 2)) {
      return WII_DISC_INCOMPLETE;
   }
   info->hashed = header[0] == 0;
   info->encrypted = header[1] == 0;
   if (!wii_disc_read(disc, GROUPS_OFFSET, groups, sizeof(groups)) ||
       !wii_disc_read(disc, REGION_OFFSET, region, sizeof(region))) {
      return WII_DISC_INCOMPLETE;
   }
   info->region = be32(region);
   for (unsigned g = 0; g < GROUPS; g++) {
      const uint32_t count = be32(groups + g * 8u);
      const uint64_t table = (uint64_t) be32(groups + g * 8u + 4u) << 2;
      for (uint32_t i = 0; i < count && i < MAX_PARTITIONS; i++) {
         uint8_t entry[8];
         if (!wii_disc_read(disc, table + i * 8u, entry, sizeof(entry))) {
            break;
         }
         if (be32(entry + 4) == 0) { /* a game; 1 is an update */
            info->game = (uint64_t) be32(entry) << 2;
            return WII_DISC_OK;
         }
      }
   }
   return WII_DISC_NO_PARTITION;
}

/* ---- Partitions ------------------------------------------------------- */

void
wii_disc_keys_from_otp(wii_disc_keys *keys, const uint8_t *otp)
{
   /* In the order of the ticket's number (WiiUBrew "Hardware/OTP"). */
   static const uint16_t places[WII_DISC_KEYS] = { 0x014, 0x348, 0x0D0 };
   for (unsigned i = 0; i < WII_DISC_KEYS; i++) {
      memcpy(keys->key[i], otp + places[i], 16);
   }
}

static bool
is_blank(const uint8_t *key)
{
   for (unsigned i = 1; i < 16u; i++) {
      if (key[i] != key[0]) {
         return false;
      }
   }
   return true;
}

static bool
is_zero(const uint8_t *data, size_t size)
{
   for (size_t i = 0; i < size; i++) {
      if (data[i] != 0) {
         return false;
      }
   }
   return true;
}

static void
decrypt(wii_disc_partition *p, const uint8_t iv[16], uint8_t *data, size_t size)
{
   memcpy(p->aes.previous, iv, 16);
   wii_aes_cbc_decrypt(&p->aes, data, size);
}

/* Use the title key that `key` gives. @return whether the first cluster then
 * has the hash of its first 1 KiB. */
static bool
try_key(wii_disc_partition *p, const uint8_t key[16])
{
   static const uint8_t zeros[16] = { 0 };
   uint8_t iv[16] = { 0 };
   uint8_t title_key[16];
   memcpy(iv, p->ticket + TICKET_TITLE, 8);
   memcpy(title_key, p->ticket + TICKET_KEY, sizeof(title_key));
   wii_aes_cbc_start(&p->aes, key, iv);
   wii_aes_cbc_decrypt(&p->aes, title_key, sizeof(title_key));
   wii_aes_cbc_start(&p->aes, title_key, zeros);
   wii_wipe(title_key, sizeof(title_key));
   uint8_t *cluster = p->clusters;
   if (!p->hashed || !wii_disc_read(p->disc, p->data, cluster, HASHES * 2u)) {
      return false;
   }
   memcpy(iv, cluster + DATA_IV, sizeof(iv));
   decrypt(p, zeros, cluster, HASHES);
   decrypt(p, iv, cluster + HASHES, HASHES);
   wii_sha1 sha1;
   uint8_t hash[20];
   wii_sha1_start(&sha1);
   wii_sha1_add(&sha1, cluster + HASHES, HASHES);
   wii_sha1_finish(&sha1, hash);
   return memcmp(hash, cluster, sizeof(hash)) == 0;
}

static wii_disc_result
find_key(wii_disc_partition *p, const wii_disc_keys *keys)
{
   wii_disc_result result = WII_DISC_NO_KEY;
   const unsigned named = p->ticket[TICKET_KEY_INDEX];
   const unsigned first = named < WII_DISC_KEYS ? named : 0u;
   for (unsigned i = 0; keys && i < WII_DISC_KEYS; i++) {
      const uint8_t *key = keys->key[(first + i) % WII_DISC_KEYS];
      if (is_blank(key)) {
         continue;
      }
      if (try_key(p, key)) {
         return WII_DISC_OK;
      }
      result = WII_DISC_WRONG_KEY;
   }
   return result;
}

wii_disc_result
wii_disc_partition_open(wii_disc_partition *partition, const wii_disc *disc,
                        const wii_disc_info *info, uint64_t offset, const wii_disc_keys *keys)
{
   uint8_t header[PARTITION_HEADER];
   wii_disc_partition *p = partition;
   memset(p, 0, sizeof(*p));
   if (offset == 0 || !wii_disc_read(disc, offset, header, sizeof(header))) {
      return WII_DISC_NO_PARTITION;
   }
   p->disc = disc;
   p->offset = offset;
   p->hashed = info->hashed;
   p->encrypted = info->encrypted;
   memcpy(p->ticket, header, sizeof(p->ticket));
   p->tmd_size = be32(header + 0x2A4);
   p->data = offset + ((uint64_t) be32(header + 0x2B8) << 2);
   const uint64_t stored = (uint64_t) be32(header + 0x2BC) << 2;
   if (p->tmd_size < TMD_CONTENTS || p->tmd_size > TMD_MAX || p->data >= disc->size) {
      return WII_DISC_NO_PARTITION;
   }
   p->tmd = malloc(p->tmd_size);
   p->room = malloc(WINDOW * CLUSTER + ALIGNMENT);
   if (!p->tmd || !p->room) {
      return WII_DISC_NO_MEMORY;
   }
   p->clusters = p->room + (ALIGNMENT - (uintptr_t) p->room % ALIGNMENT);
   if (!wii_disc_read(disc, offset + ((uint64_t) be32(header + 0x2A8) << 2), p->tmd,
                      p->tmd_size)) {
      return WII_DISC_INCOMPLETE;
   }
   p->title = be64(p->tmd + TMD_TITLE);
   p->ios = be32(p->tmd + TMD_IOS + 4u);
   /* A size of 0 is an image that somebody packed: up to the disc's end. */
   const uint64_t room = disc->size - p->data;
   const uint64_t clusters = (stored != 0 && stored < room ? stored : room) / CLUSTER;
   p->size = clusters * (p->hashed ? HASHED_DATA : CLUSTER);
   return p->encrypted ? find_key(p, keys) : WII_DISC_OK;
}

void
wii_disc_partition_close(wii_disc_partition *partition)
{
   if (partition) {
      free(partition->tmd);
      free(partition->room);
      wii_wipe(partition, sizeof(*partition));
   }
}

static uint64_t
microseconds(void)
{
   struct timespec now = { 0, 0 };
   (void) clock_gettime(CLOCK_MONOTONIC, &now);
   return (uint64_t) now.tv_sec * 1000000u + (uint64_t) now.tv_nsec / 1000u;
}

/* Have `count` clusters from `first` at the start of p->clusters, only their
 * data and one after the other. */
static bool
load_clusters(wii_disc_partition *p, uint32_t first, uint32_t count)
{
   static const uint8_t zeros[16] = { 0 };
   const uint32_t data_size = p->hashed ? HASHED_DATA : CLUSTER;
   p->count = 0;
   const uint64_t start = microseconds();
   if (!wii_disc_read(p->disc, p->data + (uint64_t) first * CLUSTER, p->clusters,
                      (size_t) count * CLUSTER)) {
      return false;
   }
   const uint64_t read = microseconds();
   for (uint32_t i = 0; i < count; i++) {
      uint8_t *cluster = p->clusters + i * CLUSTER;
      uint8_t *data = cluster + (CLUSTER - data_size);
      /* What an image leaves out is zeros, which no encrypted data is. */
      if (p->encrypted && !(p->hashed && is_zero(cluster, HASHES))) {
         uint8_t iv[16];
         memcpy(iv, p->hashed ? cluster + DATA_IV : zeros, sizeof(iv));
         decrypt(p, iv, data, data_size);
      }
      memmove(p->clusters + i * data_size, data, data_size);
   }
   p->first = first;
   p->count = count;
   p->loads++;
   p->loaded += (uint64_t) count * CLUSTER;
   p->read_us += read - start;
   p->decrypt_us += microseconds() - read;
   return true;
}

bool
wii_disc_partition_read(wii_disc_partition *partition, uint64_t offset, void *data, size_t size)
{
   wii_disc_partition *p = partition;
   if (!p || !p->clusters || (!data && size != 0) || offset > p->size ||
       size > p->size - offset) {
      return false;
   }
   const uint32_t data_size = p->hashed ? HASHED_DATA : CLUSTER;
   uint8_t *out = data;
   while (size > 0) {
      const uint32_t cluster = (uint32_t) (offset / data_size);
      if (p->count == 0 || cluster < p->first || cluster - p->first >= p->count) {
         const uint32_t last = (uint32_t) ((offset + size - 1u) / data_size);
         const uint32_t wanted = last - cluster + 1u;
         if (!load_clusters(p, cluster, wanted < WINDOW ? wanted : WINDOW)) {
            return false;
         }
      }
      const uint64_t at = offset - (uint64_t) p->first * data_size;
      const uint64_t left = (uint64_t) p->count * data_size - at;
      const size_t now = size < left ? size : (size_t) left;
      memcpy(out, p->clusters + at, now);
      out += now;
      offset += now;
      size -= now;
   }
   return true;
}
