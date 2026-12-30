/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file nand.c
 * @brief IOS FS operations over a host directory tree.
 *
 * Every guest path is validated by wii_nand_check_path() before it is joined
 * to the root, so host paths are always `<root>/<checked components>`. The
 * host calls themselves are in nand_host.c.
 */

#include "wii/nand.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "nand_host.h"
#include "wii/nand_image.h"

/* Longest host path: the root plus a guest path. */
#define HOST_PATH_MAX (WII_NAND_ROOT_MAX + WII_NAND_PATH_MAX)

/* A 512 MiB NAND in 16 KiB clusters, and the FST's inode capacity. */
#define NAND_TOTAL_CLUSTERS 0x8000u
#define NAND_TOTAL_INODES   0x17FFu

/* Deepest host directory GetUsage descends into (the root plus the IOS
 * maximum); deeper host trees cannot be NAND content. */
#define USAGE_MAX_DEPTH (WII_NAND_MAX_DEPTH + 1u)

static const wii_nand_attr s_default_attr = {
   0, 0, WII_NAND_DEFAULT_PERM, WII_NAND_DEFAULT_PERM, WII_NAND_DEFAULT_PERM, 0
};

/* ---- Path rules ------------------------------------------------------- */

static bool
component_is_valid(const char *name, size_t length)
{
   if (length == 0 || length > WII_NAND_NAME_MAX) {
      return false;
   }
   if ((length == 1 && name[0] == '.') ||
       (length == 2 && name[0] == '.' && name[1] == '.')) {
      return false;
   }
   for (size_t i = 0; i < length; i++) {
      const unsigned char c = (unsigned char) name[i];
      if (c < 0x20u || c == 0x7Fu || c == '\\' || c == ':' || c == '/') {
         return false;
      }
   }
   return true;
}

int32_t
wii_nand_check_path(const char *path, bool allow_root)
{
   if (!path || path[0] != '/') {
      return WII_FS_EINVAL;
   }
   const size_t length = strlen(path);
   if (length >= WII_NAND_PATH_MAX) {
      return WII_FS_EINVAL;
   }
   if (length == 1) {
      return allow_root ? WII_FS_OK : WII_FS_EINVAL;
   }

   unsigned depth = 0;
   size_t start = 1;
   while (start <= length) {
      const char *slash = strchr(path + start, '/');
      const size_t end = slash ? (size_t) (slash - path) : length;
      if (!component_is_valid(path + start, end - start)) {
         return WII_FS_EINVAL;
      }
      depth++;
      start = end + 1;
   }
   return depth > WII_NAND_MAX_DEPTH ? WII_FS_ETOOMANYPATHCOMP : WII_FS_OK;
}

/* Join the root and a checked guest path. "/" maps to the root itself. */
static bool
host_path(const wii_nand *nand, const char *path, char *out, size_t capacity)
{
   if (nand->root[0] == '\0') { /* never the host's own root */
      return false;
   }
   const int written = strcmp(path, "/") == 0
                          ? snprintf(out, capacity, "%s", nand->root)
                          : snprintf(out, capacity, "%s%s", nand->root, path);
   return written > 0 && (size_t) written < capacity;
}

/* Copy the parent of a checked, non-root guest path ("/a/b" -> "/a"). */
static void
parent_path(const char *path, char *out)
{
   const char *slash = strrchr(path, '/');
   size_t length = (size_t) (slash - path);
   if (length == 0) {
      length = 1;
   }
   memcpy(out, path, length);
   out[length] = '\0';
}

static wii_nand_host_kind
stat_guest(const wii_nand *nand, const char *path, uint32_t *size)
{
   if (nand->image) {
      uint32_t node;
      wii_nand_image_info info;
      if (wii_nand_image_find(nand->image, path, &node) != WII_FS_OK ||
          wii_nand_image_info_of(nand->image, node, &info) != WII_FS_OK) {
         return WII_NAND_HOST_MISSING;
      }
      if (size) {
         *size = info.size;
      }
      return info.directory ? WII_NAND_HOST_DIR : WII_NAND_HOST_FILE;
   }
   char host[HOST_PATH_MAX];
   if (!host_path(nand, path, host, sizeof(host))) {
      return WII_NAND_HOST_MISSING;
   }
   return wii_nand_host_stat(host, size);
}

/* ---- Attribute records ------------------------------------------------ */

static wii_nand_attr_record *
find_attr(wii_nand *nand, const char *path)
{
   for (unsigned i = 0; i < WII_NAND_MAX_ATTRS; i++) {
      if (nand->attrs[i].used && strcmp(nand->attrs[i].path, path) == 0) {
         return &nand->attrs[i];
      }
   }
   return NULL;
}

/* Record attributes for a path. A full table keeps the defaults, which is
 * documented as a limit rather than an error the guest could see. */
static void
store_attr(wii_nand *nand, const char *path, const wii_nand_attr *attr)
{
   wii_nand_attr_record *record = find_attr(nand, path);
   for (unsigned i = 0; !record && i < WII_NAND_MAX_ATTRS; i++) {
      if (!nand->attrs[i].used) {
         record = &nand->attrs[i];
      }
   }
   if (!record) {
      return;
   }
   record->used = true;
   snprintf(record->path, sizeof(record->path), "%s", path);
   record->attr = *attr;
}

/* True if @p path is @p base or inside it. */
static bool
path_within(const char *path, const char *base)
{
   const size_t length = strlen(base);
   return strncmp(path, base, length) == 0 && (path[length] == '\0' || path[length] == '/');
}

static void
forget_attrs(wii_nand *nand, const char *path)
{
   for (unsigned i = 0; i < WII_NAND_MAX_ATTRS; i++) {
      if (nand->attrs[i].used && path_within(nand->attrs[i].path, path)) {
         nand->attrs[i].used = false;
      }
   }
}

static void
move_attrs(wii_nand *nand, const char *from, const char *to)
{
   const size_t from_length = strlen(from);
   for (unsigned i = 0; i < WII_NAND_MAX_ATTRS; i++) {
      wii_nand_attr_record *record = &nand->attrs[i];
      if (!record->used || !path_within(record->path, from)) {
         continue;
      }
      char moved[WII_NAND_PATH_MAX];
      const int written = snprintf(moved, sizeof(moved), "%s%s", to,
                                   record->path + from_length);
      if (written <= 0 || (size_t) written >= sizeof(moved)) {
         record->used = false;
      } else {
         memcpy(record->path, moved, sizeof(moved));
      }
   }
}

/* ---- Recursive host helpers ------------------------------------------- */

typedef struct first_entry_ctx
{
   char name[256];
   bool found;
} first_entry_ctx;

static bool
take_first_entry(void *ctx, const char *name)
{
   first_entry_ctx *first = ctx;
   const int written = snprintf(first->name, sizeof(first->name), "%s", name);
   first->found = written > 0 && (size_t) written < sizeof(first->name);
   return false;
}

/* Remove everything inside a host directory. Entries are taken one at a
 * time, re-listing after each removal, because removing entries while a
 * listing is open is unspecified in POSIX. */
static bool remove_tree(const char *host);

static bool
empty_directory(const char *host)
{
   for (;;) {
      first_entry_ctx first;
      char child[HOST_PATH_MAX + 256];

      first.found = false;
      if (!wii_nand_host_list(host, take_first_entry, &first)) {
         return false;
      }
      if (!first.found) {
         return true;
      }
      const int written = snprintf(child, sizeof(child), "%s/%s", host, first.name);
      if (written <= 0 || (size_t) written >= sizeof(child) || !remove_tree(child)) {
         return false;
      }
   }
}

static bool
remove_tree(const char *host)
{
   switch (wii_nand_host_stat(host, NULL)) {
   case WII_NAND_HOST_DIR:
      return empty_directory(host) && wii_nand_host_rmdir(host);
   case WII_NAND_HOST_MISSING:
      return true;
   default:
      return wii_nand_host_remove(host);
   }
}

typedef struct usage_ctx
{
   const char *host;
   unsigned depth;
   uint32_t clusters;
   uint32_t inodes;
} usage_ctx;

static void add_usage(usage_ctx *usage, const char *host, unsigned depth);

static bool
usage_entry(void *ctx, const char *name)
{
   usage_ctx *usage = ctx;
   char child[HOST_PATH_MAX];
   const int written = snprintf(child, sizeof(child), "%s/%s", usage->host, name);

   if (component_is_valid(name, strlen(name)) && written > 0 &&
       (size_t) written < sizeof(child)) {
      add_usage(usage, child, usage->depth + 1u);
   }
   return true;
}

static void
add_usage(usage_ctx *usage, const char *host, unsigned depth)
{
   uint32_t size = 0;
   const wii_nand_host_kind kind = wii_nand_host_stat(host, &size);

   if (kind == WII_NAND_HOST_FILE) {
      usage->clusters += (size + WII_NAND_CLUSTER_SIZE - 1u) / WII_NAND_CLUSTER_SIZE;
      usage->inodes++;
   } else if (kind == WII_NAND_HOST_DIR && depth <= USAGE_MAX_DEPTH) {
      usage_ctx child = { host, depth, 0, 0 };
      usage->inodes++;
      wii_nand_host_list(host, usage_entry, &child);
      usage->clusters += child.clusters;
      usage->inodes += child.inodes;
   }
}

/* ---- Lifecycle -------------------------------------------------------- */

bool
wii_nand_init(wii_nand *nand, const char *root)
{
   if (!nand || !root) {
      return false;
   }
   memset(nand, 0, sizeof(*nand));

   size_t length = strlen(root);
   while (length > 1 && root[length - 1] == '/') {
      length--;
   }
   if (length == 0 || length >= sizeof(nand->root)) {
      return false;
   }
   memcpy(nand->root, root, length);
   nand->root[length] = '\0';
   return wii_nand_host_stat(nand->root, NULL) == WII_NAND_HOST_DIR;
}

/* Blocks that go to or come from the card at once. */
#define IO_BLOCKS 16u
#define IO_ALIGN  0x40u /* what the Wii U's file system wants */

/* A NAND file. Writes that follow each other are collected: small ones are slow
 * on a card. */
struct wii_nand_file_io
{
   FILE *file;
   uint32_t first; /* of the collected blocks */
   uint32_t count;
   uint8_t *blocks;
   uint8_t memory[IO_BLOCKS * WII_NAND_IMAGE_BLOCK + IO_ALIGN];
};

static bool
seek_block(FILE *file, uint32_t block)
{
   return fseek(file, (long) block * (long) WII_NAND_IMAGE_BLOCK, SEEK_SET) == 0;
}

static bool
write_collected(struct wii_nand_file_io *io)
{
   const uint32_t count = io->count;
   io->count = 0;
   return count == 0 || (seek_block(io->file, io->first) &&
                         fwrite(io->blocks, WII_NAND_IMAGE_BLOCK, count, io->file) == count);
}

static bool
image_read(void *context, uint32_t block, uint32_t count, void *data)
{
   struct wii_nand_file_io *io = context;
   uint8_t *out = data;
   if (!write_collected(io) || !seek_block(io->file, block)) {
      return false;
   }
   while (count > 0) {
      const uint32_t step = count < IO_BLOCKS ? count : IO_BLOCKS;
      if (fread(io->blocks, WII_NAND_IMAGE_BLOCK, step, io->file) != step) {
         return false;
      }
      memcpy(out, io->blocks, step * WII_NAND_IMAGE_BLOCK);
      out += step * WII_NAND_IMAGE_BLOCK;
      count -= step;
   }
   return true;
}

static bool
image_write(void *context, uint32_t block, const void *data)
{
   struct wii_nand_file_io *io = context;
   if (io->count == IO_BLOCKS || (io->count > 0 && block != io->first + io->count)) {
      if (!write_collected(io)) {
         return false;
      }
   }
   if (io->count == 0) {
      io->first = block;
   }
   memcpy(io->blocks + io->count * WII_NAND_IMAGE_BLOCK, data, WII_NAND_IMAGE_BLOCK);
   io->count++;
   return true;
}

static bool
image_flush(void *context)
{
   struct wii_nand_file_io *io = context;
   return write_collected(io) && wii_nand_host_sync(io->file);
}

static void
close_io(struct wii_nand_file_io *io)
{
   if (io->file) {
      fclose(io->file);
   }
   free(io);
}

/* wii_nand_open_image(), and whether the system refused the file itself. */
static bool
open_image(wii_nand *nand, const char *path, bool create, wii_nand_image_report *report,
           bool *refused)
{
   *refused = false;
   if (!nand || !path) {
      return false;
   }
   memset(nand, 0, sizeof(*nand));
   struct wii_nand_file_io *io = calloc(1, sizeof(*io));
   if (!io) {
      return false;
   }
   io->blocks = io->memory + (IO_ALIGN - (uintptr_t) io->memory % IO_ALIGN) % IO_ALIGN;
   io->file = fopen(path, "r+b");
   if (!io->file && create) {
      io->file = fopen(path, "w+b");
   }
   if (!io->file || !wii_nand_host_lock(io->file)) {
      *refused = true;
      close_io(io);
      return false;
   }
   setvbuf(io->file, NULL, _IONBF, 0); /* the blocks are buffer enough */
   const wii_nand_image_io calls = { io, image_read, image_write, image_flush };
   if (create) {
      /* Only has to differ from the last NAND that was in this file. */
      const uint64_t now[2] = { (uint64_t) time(NULL), (uint64_t) clock() };
      uint8_t id[16];
      memcpy(id, now, sizeof(id));
      if (wii_nand_image_format(&calls, id) != WII_FS_OK) {
         close_io(io);
         return false;
      }
   }
   nand->image = wii_nand_image_open(&calls, report);
   if (!nand->image) {
      close_io(io);
      return false;
   }
   nand->image_io = io;
   return true;
}

bool
wii_nand_open_image(wii_nand *nand, const char *path, bool create, wii_nand_image_report *report)
{
   bool refused;
   return open_image(nand, path, create, report, &refused);
}

/* Back to the last permanent state. Open files are gone with it. */
static int32_t
undo(wii_nand *nand)
{
   for (unsigned i = 0; i < WII_NAND_MAX_FILES; i++) {
      nand->files[i].node = UINT32_MAX;
   }
   return wii_nand_image_rollback(nand->image);
}

int32_t
wii_nand_sync(wii_nand *nand)
{
   if (!nand || !nand->image) {
      return nand ? WII_FS_OK : WII_FS_EINVAL;
   }
   if (nand->grouped) {
      return WII_FS_OK; /* with the rest, in wii_nand_end() */
   }
   const int32_t result = wii_nand_image_commit(nand->image);
   if (result != WII_FS_OK) {
      nand->sync_error = result;
      (void) undo(nand);
   }
   return result;
}

int32_t
wii_nand_begin(wii_nand *nand)
{
   if (!nand || !nand->image || nand->grouped) {
      return WII_FS_EINVAL;
   }
   const int32_t result = wii_nand_sync(nand);
   nand->grouped = result == WII_FS_OK;
   return result;
}

int32_t
wii_nand_end(wii_nand *nand, bool keep)
{
   if (!nand || !nand->grouped) {
      return WII_FS_EINVAL;
   }
   nand->grouped = false;
   return keep ? wii_nand_sync(nand) : undo(nand);
}

/* Open files that were removed or replaced: no other file may get their
 * place unnoticed. Call right after a removal. */
static void
forget_removed(wii_nand *nand)
{
   for (unsigned i = 0; i < WII_NAND_MAX_FILES; i++) {
      wii_nand_image_info info;
      if (nand->files[i].open &&
          wii_nand_image_info_of(nand->image, nand->files[i].node, &info) != WII_FS_OK) {
         nand->files[i].node = UINT32_MAX;
      }
   }
}

void
wii_nand_close_all(wii_nand *nand)
{
   if (!nand) {
      return;
   }
   for (int i = 0; i < (int) WII_NAND_MAX_FILES; i++) {
      wii_nand_close(nand, i);
   }
   if (nand->image) {
      if (nand->grouped) {
         (void) wii_nand_end(nand, false);
      }
      (void) wii_nand_sync(nand);
      wii_nand_image_close(nand->image);
      nand->image = NULL;
      close_io(nand->image_io);
      nand->image_io = NULL;
   }
}

/* mkdir that tolerates an existing directory. */
static int32_t
ensure_dir(wii_nand *nand, const char *path)
{
   const int32_t result = wii_nand_create_dir(nand, path, &s_default_attr);
   if (result == WII_FS_EEXIST && stat_guest(nand, path, NULL) == WII_NAND_HOST_DIR) {
      return WII_FS_OK;
   }
   return result;
}

/* Read a file of exactly @p size bytes. */
static bool
read_whole(wii_nand *nand, const char *path, uint8_t *data, uint32_t size)
{
   int file;
   if (wii_nand_open(nand, path, WII_NAND_MODE_READ, &file) != WII_FS_OK) {
      return false;
   }
   const bool read = wii_nand_read(nand, file, data, size) == (int32_t) size;
   wii_nand_close(nand, file);
   return read;
}

/* Write over the start of a file. */
static int32_t
write_start(wii_nand *nand, const char *path, const uint8_t *data, uint32_t size)
{
   int file;
   if (wii_nand_open(nand, path, WII_NAND_MODE_WRITE, &file) != WII_FS_OK) {
      return WII_FS_EUNKNOWN;
   }
   const bool written = wii_nand_write(nand, file, data, size) == (int32_t) size;
   return wii_nand_close(nand, file) == WII_FS_OK && written ? WII_FS_OK : WII_FS_EUNKNOWN;
}

static int32_t
install_file(wii_nand *nand, const char *path, const uint8_t *data, size_t size)
{
   if (stat_guest(nand, path, NULL) != WII_NAND_HOST_MISSING) {
      return WII_FS_OK;
   }
   const int32_t result = wii_nand_create_file(nand, path, &s_default_attr);
   return result == WII_FS_OK ? write_start(nand, path, data, (uint32_t) size) : result;
}

/* Turn IPL.E60 off in the NAND's SYSCONF. A SYSCONF that cannot be read or has
 * no such item is left as it is. */
static void
turn_off_eurgb60(wii_nand *nand)
{
   uint8_t image[WII_SYSCONF_SIZE];
   wii_sysconf_type type;
   const uint8_t *data = NULL;
   size_t length = 0;

   if (read_whole(nand, WII_SYSCONF_PATH, image, sizeof(image)) &&
       wii_sysconf_find(image, sizeof(image), "IPL.E60", &type, &data, &length) &&
       type == WII_SYSCONF_BYTE && length == 1u && data[0] != 0) {
      image[data - image] = 0;
      (void) write_start(nand, WII_SYSCONF_PATH, image, sizeof(image));
   }
}

/* Items that a NAND made by an older version lacks. */
static void
add_new_settings(wii_nand *nand)
{
   uint8_t image[WII_SYSCONF_SIZE];

   if (read_whole(nand, WII_SYSCONF_PATH, image, sizeof(image)) &&
       wii_sysconf_add_bool(image, sizeof(image), WII_SYSCONF_MOTIONPLUS_MOVIE, true)) {
      (void) write_start(nand, WII_SYSCONF_PATH, image, sizeof(image));
   }
}

int32_t
wii_nand_install_defaults(wii_nand *nand, const wii_sysconf_options *options)
{
   static const char *const dirs[] = {
      "/shared2", "/shared2/sys", "/title", "/title/00000001",
      "/title/00000001/00000002", "/title/00000001/00000002/data",
      /* IOS empties /tmp at boot; games stage saves there. */
      "/tmp",
   };
   uint8_t sysconf[WII_SYSCONF_SIZE];
   uint8_t setting[WII_SETTING_TXT_SIZE];

   if (!nand) {
      return WII_FS_EINVAL;
   }
   uint32_t left = 0;
   if (wii_nand_list_dir(nand, "/tmp", 0, NULL, NULL, &left) == WII_FS_OK && left > 0) {
      (void) wii_nand_delete(nand, "/tmp");
   }
   for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
      const int32_t result = ensure_dir(nand, dirs[i]);
      if (result != WII_FS_OK) {
         return result;
      }
   }
   if (!wii_sysconf_build(options, sysconf, sizeof(sysconf)) ||
       !wii_setting_txt_build(setting, sizeof(setting))) {
      return WII_FS_EUNKNOWN;
   }
   const int32_t result = install_file(nand, WII_SYSCONF_PATH, sysconf, sizeof(sysconf));
   if (result != WII_FS_OK) {
      return result;
   }
   turn_off_eurgb60(nand);
   add_new_settings(nand);
   return install_file(nand, WII_SETTING_TXT_PATH, setting, sizeof(setting));
}

int32_t
wii_nand_register_remote(wii_nand *nand, unsigned slot, const uint8_t bdaddr[6])
{
   static uint8_t image[WII_SYSCONF_SIZE];

   if (!nand || !bdaddr) {
      return WII_FS_EINVAL;
   }
   if (stat_guest(nand, WII_SYSCONF_PATH, NULL) != WII_NAND_HOST_FILE) {
      return WII_FS_ENOENT;
   }
   if (!read_whole(nand, WII_SYSCONF_PATH, image, sizeof(image))) {
      return WII_FS_EUNKNOWN;
   }
   if (!wii_sysconf_register_remote(image, sizeof(image), slot, bdaddr)) {
      /* Unchanged is fine when the remote is already registered. */
      const uint8_t *devices = NULL;
      size_t length = 0;
      if (wii_sysconf_find(image, sizeof(image), "BT.DINF", NULL, &devices, &length) &&
          length >= WII_SYSCONF_BT_DINF_SIZE) {
         for (unsigned i = 0; i < devices[0] && i < 10u; i++) {
            const uint8_t *record = devices + 1 + i * 70u;
            bool same = true;
            for (unsigned b = 0; b < 6u; b++) {
               same = same && record[b] == bdaddr[5u - b];
            }
            if (same) {
               return WII_FS_OK;
            }
         }
      }
      return WII_FS_EUNKNOWN;
   }
   return write_start(nand, WII_SYSCONF_PATH, image, sizeof(image));
}

/* ---- Directory operations --------------------------------------------- */

/* Shared checks for creating @p path: valid, parent a directory, absent. */
static int32_t
check_create(wii_nand *nand, const char *path, char *host, size_t capacity)
{
   char parent[WII_NAND_PATH_MAX];

   const int32_t valid = wii_nand_check_path(path, false);
   if (valid != WII_FS_OK) {
      return valid;
   }
   parent_path(path, parent);
   const wii_nand_host_kind parent_kind = stat_guest(nand, parent, NULL);
   if (parent_kind == WII_NAND_HOST_MISSING) {
      return WII_FS_ENOENT;
   }
   if (parent_kind != WII_NAND_HOST_DIR) {
      return WII_FS_EINVAL;
   }
   if (!host_path(nand, path, host, capacity)) {
      return WII_FS_EINVAL;
   }
   if (wii_nand_host_stat(host, NULL) != WII_NAND_HOST_MISSING) {
      return WII_FS_EEXIST;
   }
   return WII_FS_OK;
}

int32_t
wii_nand_create_dir(wii_nand *nand, const char *path, const wii_nand_attr *attr)
{
   char host[HOST_PATH_MAX];

   if (!nand) {
      return WII_FS_EINVAL;
   }
   if (nand->image) {
      return wii_nand_image_create(nand->image, path, true, attr ? attr : &s_default_attr, NULL);
   }
   const int32_t result = check_create(nand, path, host, sizeof(host));
   if (result != WII_FS_OK) {
      return result;
   }
   if (!wii_nand_host_mkdir(host)) {
      return WII_FS_EUNKNOWN;
   }
   store_attr(nand, path, attr ? attr : &s_default_attr);
   return WII_FS_OK;
}

int32_t
wii_nand_create_file(wii_nand *nand, const char *path, const wii_nand_attr *attr)
{
   char host[HOST_PATH_MAX];

   if (!nand) {
      return WII_FS_EINVAL;
   }
   if (nand->image) {
      return wii_nand_image_create(nand->image, path, false, attr ? attr : &s_default_attr, NULL);
   }
   const int32_t result = check_create(nand, path, host, sizeof(host));
   if (result != WII_FS_OK) {
      return result;
   }
   FILE *file = fopen(host, "wb");
   if (!file || fclose(file) != 0) {
      return WII_FS_EUNKNOWN;
   }
   store_attr(nand, path, attr ? attr : &s_default_attr);
   return WII_FS_OK;
}

int32_t
wii_nand_delete(wii_nand *nand, const char *path)
{
   char host[HOST_PATH_MAX];

   if (!nand) {
      return WII_FS_EINVAL;
   }
   if (nand->image) {
      const int32_t result = wii_nand_image_remove(nand->image, path);
      forget_removed(nand);
      return result;
   }
   const int32_t valid = wii_nand_check_path(path, false);
   if (valid != WII_FS_OK) {
      return valid;
   }
   if (!host_path(nand, path, host, sizeof(host))) {
      return WII_FS_EINVAL;
   }
   if (wii_nand_host_stat(host, NULL) == WII_NAND_HOST_MISSING) {
      return WII_FS_ENOENT;
   }
   if (!remove_tree(host)) {
      return WII_FS_EUNKNOWN;
   }
   forget_attrs(nand, path);
   return WII_FS_OK;
}

int32_t
wii_nand_rename(wii_nand *nand, const char *from, const char *to)
{
   char host_from[HOST_PATH_MAX];
   char host_to[HOST_PATH_MAX];
   char parent[WII_NAND_PATH_MAX];

   if (!nand) {
      return WII_FS_EINVAL;
   }
   int32_t result = wii_nand_check_path(from, false);
   if (result == WII_FS_OK) {
      result = wii_nand_check_path(to, false);
   }
   if (result != WII_FS_OK) {
      return result;
   }
   if (nand->image) {
      result = wii_nand_image_rename(nand->image, from, to);
      forget_removed(nand);
      return result == WII_FS_OK ? wii_nand_sync(nand) : result;
   }
   if (!host_path(nand, from, host_from, sizeof(host_from)) ||
       !host_path(nand, to, host_to, sizeof(host_to))) {
      return WII_FS_EINVAL;
   }

   const wii_nand_host_kind kind = wii_nand_host_stat(host_from, NULL);
   if (kind == WII_NAND_HOST_MISSING) {
      return WII_FS_ENOENT;
   }
   if (strcmp(from, to) == 0) {
      return WII_FS_OK;
   }
   if (path_within(to, from) || path_within(from, to)) {
      return WII_FS_EINVAL; /* into itself, or over what it is in */
   }
   parent_path(to, parent);
   const wii_nand_host_kind parent_kind = stat_guest(nand, parent, NULL);
   if (parent_kind == WII_NAND_HOST_MISSING) {
      return WII_FS_ENOENT;
   }
   if (parent_kind != WII_NAND_HOST_DIR) {
      return WII_FS_EINVAL;
   }

   const wii_nand_host_kind target = wii_nand_host_stat(host_to, NULL);
   if (target != WII_NAND_HOST_MISSING) {
      if (target != kind) {
         return WII_FS_EINVAL;
      }
      if (!remove_tree(host_to)) {
         return WII_FS_EUNKNOWN;
      }
      forget_attrs(nand, to);
   }
   if (!wii_nand_host_rename(host_from, host_to)) {
      return WII_FS_EUNKNOWN;
   }
   move_attrs(nand, from, to);
   return WII_FS_OK;
}

int32_t
wii_nand_get_attr(wii_nand *nand, const char *path, wii_nand_attr *attr)
{
   if (!nand || !attr) {
      return WII_FS_EINVAL;
   }
   const int32_t valid = wii_nand_check_path(path, true);
   if (valid != WII_FS_OK) {
      return valid;
   }
   if (stat_guest(nand, path, NULL) == WII_NAND_HOST_MISSING) {
      return WII_FS_ENOENT;
   }
   if (nand->image) {
      uint32_t node;
      wii_nand_image_info info;
      const int32_t result = wii_nand_image_find(nand->image, path, &node);
      if (result == WII_FS_OK) {
         (void) wii_nand_image_info_of(nand->image, node, &info);
         *attr = info.attr;
      }
      return result;
   }
   const wii_nand_attr_record *record = find_attr(nand, path);
   *attr = record ? record->attr : s_default_attr;
   return WII_FS_OK;
}

int32_t
wii_nand_set_attr(wii_nand *nand, const char *path, const wii_nand_attr *attr)
{
   if (!nand || !attr) {
      return WII_FS_EINVAL;
   }
   const int32_t valid = wii_nand_check_path(path, true);
   if (valid != WII_FS_OK) {
      return valid;
   }
   if (stat_guest(nand, path, NULL) == WII_NAND_HOST_MISSING) {
      return WII_FS_ENOENT;
   }
   if (nand->image) {
      uint32_t node;
      const int32_t result = wii_nand_image_find(nand->image, path, &node);
      return result == WII_FS_OK ? wii_nand_image_set_attr(nand->image, node, attr) : result;
   }
   store_attr(nand, path, attr);
   return WII_FS_OK;
}

/* Finds the smallest valid name greater than @p after (or the smallest of
 * all when @p after is empty), and counts valid names. */
typedef struct next_name_ctx
{
   const char *after;
   char best[WII_NAND_NAME_MAX + 1u];
   bool found;
   uint32_t total;
} next_name_ctx;

static bool
consider_name(void *ctx, const char *name)
{
   next_name_ctx *next = ctx;
   if (!component_is_valid(name, strlen(name))) {
      return true;
   }
   next->total++;
   if (next->after[0] != '\0' && strcmp(name, next->after) <= 0) {
      return true;
   }
   if (!next->found || strcmp(name, next->best) < 0) {
      snprintf(next->best, sizeof(next->best), "%s", name);
      next->found = true;
   }
   return true;
}

int32_t
wii_nand_list_dir(wii_nand *nand, const char *path, uint32_t max_count,
                  wii_nand_name_fn fn, void *ctx, uint32_t *count)
{
   char host[HOST_PATH_MAX];

   if (!nand || !count) {
      return WII_FS_EINVAL;
   }
   const int32_t valid = wii_nand_check_path(path, true);
   if (valid != WII_FS_OK) {
      return valid;
   }
   uint32_t node = 0;
   if (nand->image) {
      (void) wii_nand_image_find(nand->image, path, &node);
   } else if (!host_path(nand, path, host, sizeof(host))) {
      return WII_FS_EINVAL;
   }
   const wii_nand_host_kind kind = stat_guest(nand, path, NULL);
   if (kind == WII_NAND_HOST_MISSING) {
      return WII_FS_ENOENT;
   }
   if (kind != WII_NAND_HOST_DIR) {
      return WII_FS_EINVAL;
   }

   /* Emit names in byte order by repeatedly finding the next one. This is
    * quadratic, but NAND directories are small and it needs no allocation. */
   char last[WII_NAND_NAME_MAX + 1u] = "";
   uint32_t written = 0;
   for (;;) {
      next_name_ctx next;
      next.after = last;
      next.found = false;
      next.total = 0;
      if (nand->image ? wii_nand_image_list(nand->image, node, consider_name, &next) != WII_FS_OK
                      : !wii_nand_host_list(host, consider_name, &next)) {
         return WII_FS_EUNKNOWN;
      }
      if (!fn) {
         *count = next.total;
         return WII_FS_OK;
      }
      if (!next.found || written == max_count || !fn(ctx, next.best)) {
         break;
      }
      written++;
      memcpy(last, next.best, sizeof(last));
   }
   *count = written;
   return WII_FS_OK;
}

typedef struct name_buffer
{
   char *names;
   size_t capacity;
   size_t used;
} name_buffer;

static bool
append_name(void *ctx, const char *name)
{
   name_buffer *buffer = ctx;
   const size_t length = strlen(name) + 1u;
   if (buffer->used + length > buffer->capacity) {
      return false;
   }
   memcpy(buffer->names + buffer->used, name, length);
   buffer->used += length;
   return true;
}

int32_t
wii_nand_read_dir(wii_nand *nand, const char *path, char *names, size_t capacity,
                  uint32_t max_count, uint32_t *count)
{
   name_buffer buffer = { names, capacity, 0 };
   return wii_nand_list_dir(nand, path, max_count, names ? append_name : NULL, &buffer,
                            count);
}

int32_t
wii_nand_get_usage(wii_nand *nand, const char *path, uint32_t *clusters,
                   uint32_t *inodes)
{
   char host[HOST_PATH_MAX];

   if (!nand || !clusters || !inodes) {
      return WII_FS_EINVAL;
   }
   const int32_t valid = wii_nand_check_path(path, true);
   if (valid != WII_FS_OK) {
      return valid;
   }
   uint32_t node = 0;
   if (nand->image) {
      (void) wii_nand_image_find(nand->image, path, &node);
   } else if (!host_path(nand, path, host, sizeof(host))) {
      return WII_FS_EINVAL;
   }
   const wii_nand_host_kind kind = stat_guest(nand, path, NULL);
   if (kind == WII_NAND_HOST_MISSING) {
      return WII_FS_ENOENT;
   }
   if (kind != WII_NAND_HOST_DIR) {
      return WII_FS_EINVAL;
   }

   if (nand->image) {
      wii_nand_image_tree_usage(nand->image, node, clusters, inodes);
      return WII_FS_OK;
   }
   usage_ctx usage = { host, 0, 0, 0 };
   add_usage(&usage, host, 1u);
   *clusters = usage.clusters;
   *inodes = usage.inodes;
   return WII_FS_OK;
}

int32_t
wii_nand_get_stats(wii_nand *nand, wii_nand_stats *stats)
{
   uint32_t clusters = 0;
   uint32_t inodes = 0;

   if (!stats) {
      return WII_FS_EINVAL;
   }
   const int32_t result = wii_nand_get_usage(nand, "/", &clusters, &inodes);
   if (result != WII_FS_OK) {
      return result;
   }
   memset(stats, 0, sizeof(*stats));
   stats->cluster_size = WII_NAND_CLUSTER_SIZE;
   stats->used_clusters = clusters < NAND_TOTAL_CLUSTERS ? clusters : NAND_TOTAL_CLUSTERS;
   stats->free_clusters = NAND_TOTAL_CLUSTERS - stats->used_clusters;
   stats->used_inodes = inodes < NAND_TOTAL_INODES ? inodes : NAND_TOTAL_INODES;
   stats->free_inodes = NAND_TOTAL_INODES - stats->used_inodes;
   return WII_FS_OK;
}

/* ---- Files ------------------------------------------------------------ */

static wii_nand_file *
file_slot(wii_nand *nand, int handle)
{
   if (!nand || handle < 0 || handle >= (int) WII_NAND_MAX_FILES ||
       !nand->files[handle].open) {
      return NULL;
   }
   return &nand->files[handle];
}

static bool
file_size(const wii_nand *nand, const wii_nand_file *file, uint32_t *size)
{
   if (nand->image) {
      wii_nand_image_info info;
      if (wii_nand_image_info_of(nand->image, file->node, &info) != WII_FS_OK) {
         return false;
      }
      *size = info.size;
      return true;
   }
   FILE *stream = file->stream;
   if (fseek(stream, 0, SEEK_END) != 0) {
      return false;
   }
   const long end = ftell(stream);
   if (end < 0) {
      return false;
   }
   *size = (unsigned long) end > UINT32_MAX ? UINT32_MAX : (uint32_t) end;
   return true;
}

int32_t
wii_nand_open(wii_nand *nand, const char *path, uint32_t mode, int *handle)
{
   char host[HOST_PATH_MAX];

   if (!nand || !handle || (mode & ~(WII_NAND_MODE_READ | WII_NAND_MODE_WRITE)) != 0) {
      return WII_FS_EINVAL;
   }
   const int32_t valid = wii_nand_check_path(path, false);
   if (valid != WII_FS_OK) {
      return valid;
   }
   if (!nand->image && !host_path(nand, path, host, sizeof(host))) {
      return WII_FS_EINVAL;
   }
   const wii_nand_host_kind kind = stat_guest(nand, path, NULL);
   if (kind == WII_NAND_HOST_MISSING) {
      return WII_FS_ENOENT;
   }
   if (kind != WII_NAND_HOST_FILE) {
      return WII_FS_EINVAL;
   }

   int slot = -1;
   for (int i = 0; i < (int) WII_NAND_MAX_FILES && slot < 0; i++) {
      if (!nand->files[i].open) {
         slot = i;
      }
   }
   if (slot < 0) {
      return WII_FS_EFDEXHAUSTED;
   }

   wii_nand_file opened = { .open = true, .mode = mode };
   if (nand->image) {
      (void) wii_nand_image_find(nand->image, path, &opened.node);
   } else {
      /* "r+b" never truncates, matching IOS's write mode. */
      opened.stream = fopen(host, (mode & WII_NAND_MODE_WRITE) ? "r+b" : "rb");
      if (!opened.stream) {
         return WII_FS_EACCESS;
      }
   }
   nand->files[slot] = opened;
   *handle = slot;
   return WII_FS_OK;
}

int32_t
wii_nand_close(wii_nand *nand, int handle)
{
   wii_nand_file *file = file_slot(nand, handle);
   if (!file) {
      return WII_FS_EINVAL;
   }
   if (file->stream) {
      fclose(file->stream);
   }
   const bool written = file->written;
   memset(file, 0, sizeof(*file));
   return written ? wii_nand_sync(nand) : WII_FS_OK;
}

int32_t
wii_nand_read(wii_nand *nand, int handle, void *buffer, uint32_t length)
{
   wii_nand_file *file = file_slot(nand, handle);
   if (!file || (!buffer && length != 0)) {
      return WII_FS_EINVAL;
   }
   if (!(file->mode & WII_NAND_MODE_READ)) {
      return WII_FS_EACCESS;
   }
   if (length > (uint32_t) INT32_MAX) {
      length = (uint32_t) INT32_MAX;
   }
   if (nand->image) {
      const int32_t result =
         wii_nand_image_read(nand->image, file->node, file->position, buffer, length);
      if (result > 0) {
         file->position += (uint32_t) result;
      }
      return result;
   }
   if (fseek(file->stream, (long) file->position, SEEK_SET) != 0) {
      return WII_FS_EUNKNOWN;
   }
   const size_t count = fread(buffer, 1, length, file->stream);
   if (count < length && ferror(file->stream)) {
      clearerr(file->stream);
      return WII_FS_EUNKNOWN;
   }
   file->position += (uint32_t) count;
   return (int32_t) count;
}

int32_t
wii_nand_write(wii_nand *nand, int handle, const void *buffer, uint32_t length)
{
   wii_nand_file *file = file_slot(nand, handle);
   if (!file || (!buffer && length != 0)) {
      return WII_FS_EINVAL;
   }
   if (!(file->mode & WII_NAND_MODE_WRITE)) {
      return WII_FS_EACCESS;
   }
   if (length > (uint32_t) INT32_MAX ||
       (uint64_t) file->position + length > UINT32_MAX) {
      return WII_FS_ENOSPC;
   }
   if (nand->image) {
      const int32_t result =
         wii_nand_image_write(nand->image, file->node, file->position, buffer, length);
      if (result >= 0) {
         file->position += (uint32_t) result;
         file->written = file->written || result > 0;
      }
      return result;
   }
   if (fseek(file->stream, (long) file->position, SEEK_SET) != 0) {
      return WII_FS_EUNKNOWN;
   }
   const size_t count = fwrite(buffer, 1, length, file->stream);
   /* Flush so other descriptors on the same file see the data at once. */
   if (fflush(file->stream) != 0 || count != length) {
      clearerr(file->stream);
      return WII_FS_ENOSPC;
   }
   file->position += (uint32_t) count;
   return (int32_t) count;
}

int32_t
wii_nand_seek(wii_nand *nand, int handle, int32_t offset, uint32_t whence)
{
   wii_nand_file *file = file_slot(nand, handle);
   uint32_t size = 0;

   if (!file) {
      return WII_FS_EINVAL;
   }
   if (!file_size(nand, file, &size)) {
      return WII_FS_EUNKNOWN;
   }

   int64_t base = 0;
   switch (whence) {
   case 0:
      base = 0;
      break;
   case 1:
      base = file->position;
      break;
   case 2:
      base = size;
      break;
   default:
      return WII_FS_EINVAL;
   }
   const int64_t target = base + offset;
   if (target < 0 || target > (int64_t) size || target > INT32_MAX) {
      return WII_FS_EINVAL;
   }
   file->position = (uint32_t) target;
   return (int32_t) target;
}

int32_t
wii_nand_file_stats(wii_nand *nand, int handle, uint32_t *size, uint32_t *position)
{
   wii_nand_file *file = file_slot(nand, handle);
   if (!file || !size || !position) {
      return WII_FS_EINVAL;
   }
   if (!file_size(nand, file, size)) {
      return WII_FS_EUNKNOWN;
   }
   *position = file->position;
   return WII_FS_OK;
}

int32_t
wii_nand_wipe(wii_nand *nand)
{
   if (!nand || nand->image || nand->root[0] == '\0') {
      return WII_FS_EINVAL;
   }
   wii_nand_close_all(nand);
   memset(nand->attrs, 0, sizeof(nand->attrs));
   return empty_directory(nand->root) ? WII_FS_OK : WII_FS_EUNKNOWN;
}

/* ---- Copying ---------------------------------------------------------- */

#define COPY_CHUNK 0x40000u
#define COPY_NAMES 0x8000u
#define COPY_SYNC  1024u /* clusters */

typedef struct copy_job
{
   wii_nand *from;
   wii_nand *to;
   wii_nand_copy_fn fn;
   void *ctx;
   uint8_t *chunk;
   uint32_t clusters;
   uint32_t synced; /* clusters that are permanent */
} copy_job;

static int32_t
copy_file(copy_job *job, const char *path)
{
   int in;
   int out;
   /* Anew, so that nothing is left of a longer one. */
   int32_t result = wii_nand_delete(job->to, path);
   if (result != WII_FS_OK && result != WII_FS_ENOENT) {
      return result;
   }
   wii_nand_attr attr;
   result = wii_nand_get_attr(job->from, path, &attr);
   if (result == WII_FS_OK) {
      result = wii_nand_create_file(job->to, path, &attr);
   }
   if (result == WII_FS_OK) {
      result = wii_nand_open(job->from, path, WII_NAND_MODE_READ, &in);
   }
   if (result != WII_FS_OK) {
      return result;
   }
   result = wii_nand_open(job->to, path, WII_NAND_MODE_WRITE, &out);
   if (result != WII_FS_OK) {
      wii_nand_close(job->from, in);
      return result;
   }
   uint32_t size = 0;
   uint32_t position = 0;
   result = wii_nand_file_stats(job->from, in, &size, &position);
   for (uint32_t done = 0; result == WII_FS_OK && done < size;) {
      if (job->fn && !job->fn(job->ctx, job->clusters)) {
         result = WII_FS_EACCESS;
         break;
      }
      const uint32_t want = size - done < COPY_CHUNK ? size - done : COPY_CHUNK;
      const int32_t count = wii_nand_read(job->from, in, job->chunk, want);
      if (count != (int32_t) want) {
         result = count < 0 ? count : WII_FS_ECORRUPT;
         break;
      }
      const int32_t written = wii_nand_write(job->to, out, job->chunk, want);
      if (written != (int32_t) want) {
         result = written < 0 ? written : WII_FS_ENOSPC;
      }
      done += want;
      job->clusters += (want + WII_NAND_CLUSTER_SIZE - 1u) / WII_NAND_CLUSTER_SIZE;
   }
   wii_nand_close(job->from, in);
   /* Not after every small file: that is slow. */
   job->to->files[out].written = false;
   wii_nand_close(job->to, out);
   if (result == WII_FS_OK && job->clusters - job->synced >= COPY_SYNC) {
      job->synced = job->clusters;
      result = wii_nand_sync(job->to);
   }
   return result;
}

static int32_t
copy_directory(copy_job *job, const char *path)
{
   char *names = malloc(COPY_NAMES);
   uint32_t count = 0;
   if (!names) {
      return WII_FS_EUNKNOWN;
   }
   int32_t result = wii_nand_read_dir(job->from, path, names, COPY_NAMES, UINT32_MAX, &count);
   const char *name = names;
   for (uint32_t i = 0; result == WII_FS_OK && i < count; i++, name += strlen(name) + 1u) {
      char child[WII_NAND_PATH_MAX];
      const int length =
         snprintf(child, sizeof(child), "%s/%s", strcmp(path, "/") == 0 ? "" : path, name);
      if (strncmp(name, "._", 2) == 0 || length < 0 || (size_t) length >= sizeof(child) ||
          wii_nand_check_path(child, false) != WII_FS_OK) {
         continue;
      }
      if (stat_guest(job->from, child, NULL) == WII_NAND_HOST_DIR) {
         wii_nand_attr attr;
         result = wii_nand_get_attr(job->from, child, &attr);
         if (result == WII_FS_OK) {
            result = wii_nand_create_dir(job->to, child, &attr);
         }
         if (result == WII_FS_OK || result == WII_FS_EEXIST) {
            result = copy_directory(job, child);
         }
      } else {
         result = copy_file(job, child);
      }
   }
   free(names);
   return result;
}

int32_t
wii_nand_copy(wii_nand *from, wii_nand *to, wii_nand_copy_fn fn, void *ctx)
{
   if (!from || !to || from == to) {
      return WII_FS_EINVAL;
   }
   copy_job job = { from, to, fn, ctx, malloc(COPY_CHUNK), 0, 0 };
   if (!job.chunk) {
      return WII_FS_EUNKNOWN;
   }
   const int32_t result = copy_directory(&job, "/");
   free(job.chunk);
   return result == WII_FS_OK ? wii_nand_sync(to) : result;
}

/* ---- Where a host keeps it -------------------------------------------- */

static bool
new_name(const char *file, char *name, size_t size)
{
   const int length = snprintf(name, size, "%s.new", file);
   return length > 0 && (size_t) length < size;
}

/* Close a NAND file made under its other name, and give it its own. */
static int32_t
finish_new(wii_nand *nand, const char *name, const char *file, int32_t result)
{
   wii_nand_close_all(nand);
   if (result == WII_FS_OK) {
      result = nand->sync_error;
   }
   if (result == WII_FS_OK && !wii_nand_host_rename(name, file)) {
      result = WII_FS_EUNKNOWN;
   }
   if (result != WII_FS_OK) {
      (void) wii_nand_host_remove(name);
   }
   return result;
}

wii_nand_store
wii_nand_open_store(wii_nand *nand, const char *file, const char *folder)
{
   char name[HOST_PATH_MAX];
   uint32_t entries = 0;
   if (!nand || !file || !folder || !new_name(file, name, sizeof(name))) {
      return WII_NAND_STORE_NONE;
   }
   if (wii_nand_host_stat(file, NULL) != WII_NAND_HOST_MISSING) {
      bool refused;
      return open_image(nand, file, false, NULL, &refused) ? WII_NAND_STORE_FILE
             : refused                                     ? WII_NAND_STORE_BUSY
                                                           : WII_NAND_STORE_DAMAGED;
   }
   if (wii_nand_init(nand, folder) &&
       wii_nand_list_dir(nand, "/", 0, NULL, NULL, &entries) == WII_FS_OK && entries > 0) {
      return WII_NAND_STORE_FOLDER;
   }
   if (!wii_nand_open_image(nand, name, true, NULL) ||
       finish_new(nand, name, file, WII_FS_OK) != WII_FS_OK ||
       !wii_nand_open_image(nand, file, false, NULL)) {
      return WII_NAND_STORE_NONE;
   }
   return WII_NAND_STORE_NEW;
}

int32_t
wii_nand_move_in(const char *file, const char *folder, wii_nand_copy_fn fn, void *ctx)
{
   char name[HOST_PATH_MAX];
   if (!file || !folder || !new_name(file, name, sizeof(name))) {
      return WII_FS_EINVAL;
   }
   if (wii_nand_host_stat(file, NULL) != WII_NAND_HOST_MISSING) {
      return WII_FS_EEXIST;
   }
   wii_nand *nands = calloc(2, sizeof(*nands));
   if (!nands) {
      return WII_FS_EUNKNOWN;
   }
   int32_t result = WII_FS_ENOENT;
   if (wii_nand_init(&nands[0], folder)) {
      result = WII_FS_EUNKNOWN;
      if (wii_nand_open_image(&nands[1], name, true, NULL)) {
         result = wii_nand_copy(&nands[0], &nands[1], fn, ctx);
         result = finish_new(&nands[1], name, file, result);
      }
   }
   free(nands);
   return result;
}

uint8_t *
wii_nand_load(wii_nand *nand, const char *path, size_t *size)
{
   int file;
   uint32_t length = 0;
   uint32_t position = 0;
   uint8_t *data = NULL;
   if (!size || wii_nand_open(nand, path, WII_NAND_MODE_READ, &file) != WII_FS_OK) {
      return NULL;
   }
   if (wii_nand_file_stats(nand, file, &length, &position) == WII_FS_OK && length > 0) {
      data = malloc(length);
      if (data && wii_nand_read(nand, file, data, length) != (int32_t) length) {
         free(data);
         data = NULL;
      }
   }
   wii_nand_close(nand, file);
   *size = data ? length : 0;
   return data;
}
