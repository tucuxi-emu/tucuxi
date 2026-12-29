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
#include <string.h>

#include "nand_host.h"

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

void
wii_nand_close_all(wii_nand *nand)
{
   if (!nand) {
      return;
   }
   for (int i = 0; i < (int) WII_NAND_MAX_FILES; i++) {
      wii_nand_close(nand, i);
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

static int32_t
install_file(wii_nand *nand, const char *path, const uint8_t *data, size_t size)
{
   char host[HOST_PATH_MAX];

   if (stat_guest(nand, path, NULL) != WII_NAND_HOST_MISSING) {
      return WII_FS_OK;
   }
   if (!host_path(nand, path, host, sizeof(host))) {
      return WII_FS_EINVAL;
   }
   FILE *file = fopen(host, "wb");
   if (!file) {
      return WII_FS_EUNKNOWN;
   }
   const bool written = fwrite(data, 1, size, file) == size;
   return fclose(file) == 0 && written ? WII_FS_OK : WII_FS_EUNKNOWN;
}

/* Turn IPL.E60 off in the NAND's SYSCONF, in place. A SYSCONF that cannot be
 * read or has no such item is left as it is. */
static void
turn_off_eurgb60(wii_nand *nand)
{
   uint8_t image[WII_SYSCONF_SIZE];
   char host[HOST_PATH_MAX];
   wii_sysconf_type type;
   const uint8_t *data = NULL;
   size_t length = 0;

   if (!host_path(nand, WII_SYSCONF_PATH, host, sizeof(host))) {
      return;
   }
   FILE *file = fopen(host, "r+b");
   if (!file) {
      return;
   }
   if (fread(image, 1, sizeof(image), file) == sizeof(image) &&
       wii_sysconf_find(image, sizeof(image), "IPL.E60", &type, &data, &length) &&
       type == WII_SYSCONF_BYTE && length == 1u && data[0] != 0 &&
       fseek(file, (long) (data - image), SEEK_SET) == 0) {
      fputc(0, file);
   }
   fclose(file);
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
   return install_file(nand, WII_SETTING_TXT_PATH, setting, sizeof(setting));
}

int32_t
wii_nand_register_remote(wii_nand *nand, unsigned slot, const uint8_t bdaddr[6])
{
   static uint8_t image[WII_SYSCONF_SIZE];
   char host[HOST_PATH_MAX];

   if (!nand || !bdaddr) {
      return WII_FS_EINVAL;
   }
   if (stat_guest(nand, WII_SYSCONF_PATH, NULL) != WII_NAND_HOST_FILE) {
      return WII_FS_ENOENT;
   }
   if (!host_path(nand, WII_SYSCONF_PATH, host, sizeof(host))) {
      return WII_FS_EINVAL;
   }
   FILE *file = fopen(host, "rb");
   if (!file) {
      return WII_FS_EUNKNOWN;
   }
   const bool read = fread(image, 1, sizeof(image), file) == sizeof(image);
   fclose(file);
   if (!read) {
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
   file = fopen(host, "r+b");
   if (!file) {
      return WII_FS_EUNKNOWN;
   }
   const bool written = fwrite(image, 1, sizeof(image), file) == sizeof(image);
   return fclose(file) == 0 && written ? WII_FS_OK : WII_FS_EUNKNOWN;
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
   if (path_within(to, from)) {
      return WII_FS_EINVAL;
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
   if (!host_path(nand, path, host, sizeof(host))) {
      return WII_FS_EINVAL;
   }
   const wii_nand_host_kind kind = wii_nand_host_stat(host, NULL);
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
      if (!wii_nand_host_list(host, consider_name, &next)) {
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
   if (!host_path(nand, path, host, sizeof(host))) {
      return WII_FS_EINVAL;
   }
   const wii_nand_host_kind kind = wii_nand_host_stat(host, NULL);
   if (kind == WII_NAND_HOST_MISSING) {
      return WII_FS_ENOENT;
   }
   if (kind != WII_NAND_HOST_DIR) {
      return WII_FS_EINVAL;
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
       !nand->files[handle].stream) {
      return NULL;
   }
   return &nand->files[handle];
}

static bool
stream_size(FILE *stream, uint32_t *size)
{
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
   if (!host_path(nand, path, host, sizeof(host))) {
      return WII_FS_EINVAL;
   }
   const wii_nand_host_kind kind = wii_nand_host_stat(host, NULL);
   if (kind == WII_NAND_HOST_MISSING) {
      return WII_FS_ENOENT;
   }
   if (kind != WII_NAND_HOST_FILE) {
      return WII_FS_EINVAL;
   }

   int slot = -1;
   for (int i = 0; i < (int) WII_NAND_MAX_FILES && slot < 0; i++) {
      if (!nand->files[i].stream) {
         slot = i;
      }
   }
   if (slot < 0) {
      return WII_FS_EFDEXHAUSTED;
   }

   /* "r+b" never truncates, matching IOS's write mode. */
   FILE *stream = fopen(host, (mode & WII_NAND_MODE_WRITE) ? "r+b" : "rb");
   if (!stream) {
      return WII_FS_EACCESS;
   }
   nand->files[slot].stream = stream;
   nand->files[slot].mode = mode;
   nand->files[slot].position = 0;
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
   fclose(file->stream);
   memset(file, 0, sizeof(*file));
   return WII_FS_OK;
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
   if (!stream_size(file->stream, &size)) {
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
   if (!stream_size(file->stream, size)) {
      return WII_FS_EUNKNOWN;
   }
   *position = file->position;
   return WII_FS_OK;
}

int32_t
wii_nand_wipe(wii_nand *nand)
{
   if (!nand || nand->root[0] == '\0') {
      return WII_FS_EINVAL;
   }
   wii_nand_close_all(nand);
   memset(nand->attrs, 0, sizeof(nand->attrs));
   return empty_directory(nand->root) ? WII_FS_OK : WII_FS_EUNKNOWN;
}
