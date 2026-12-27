/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file sd.c
 * @brief A FAT32 SD card laid out from a host folder, synced back on demand.
 *
 * Layout: an MBR, then one FAT32 partition at WII_SD_PARTITION_START with
 * 32 reserved sectors, two FATs and 32 KiB clusters. The root directory is
 * cluster 2; every other directory and file follows in a depth-first walk of
 * the folder, each in one contiguous run of clusters. A sector's original
 * contents are computed on demand (see base_sector()); guest writes live in
 * an overlay keyed by sector.
 */

#include "wii/sd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nand_host.h"

#define SECTOR WII_SD_SECTOR
#define PART_START WII_SD_PARTITION_START
#define RESERVED 32u
#define FATS 2u
#define SPC 64u /* sectors per cluster: 32 KiB */
#define CLUSTER_BYTES (SPC * SECTOR)
#define ROOT_CLUSTER 2u
#define MIN_CARD_SECTORS (8u * 1024u * 1024u * 2u)  /* 8 GiB */
#define MAX_CARD_SECTORS (32u * 1024u * 1024u * 2u) /* 32 GiB */
#define FAT_EOC 0x0FFFFFFFu
#define FAT_MASK 0x0FFFFFFFu
#define ATTR_DIR 0x10u
#define ATTR_ARCHIVE 0x20u
#define ATTR_LFN 0x0Fu
#define ATTR_VOLUME 0x08u
#define NAME_MAX_BYTES 255u
#define PATH_MAX_BYTES 1024u
#define MAX_DEPTH 32u
#define NONE UINT32_MAX
#define FILE_CACHE 4u
#define OVERLAY_PAGE 256u /* sectors in one overlay allocation */
/* 2026-01-01 00:00, the timestamp every packed entry carries. */
#define FAT_DATE ((uint16_t) (((2026u - 1980u) << 9) | (1u << 5) | 1u))
#define FAT_TIME 0u

typedef struct sd_node
{
   char *rel;  /* "" for the root, else "a/b/c" */
   const char *name;
   uint32_t parent;
   uint32_t first_child;
   uint32_t next_sibling;
   bool dir;
   bool seen;
   uint32_t size;
   uint32_t first;    /* first cluster, 0 for an empty file */
   uint32_t clusters; /* clusters in the run */
   uint8_t *dirdata;  /* directories: their entries */
   uint32_t dirbytes;
} sd_node;

typedef struct sd_file_cache
{
   uint32_t node;
   FILE *file;
} sd_file_cache;

struct wii_sd
{
   char *root;
   uint32_t card_sectors;
   uint32_t total;       /* partition sectors */
   uint32_t fat_sectors; /* per FAT */
   uint32_t data_start;  /* partition-relative */
   uint32_t clusters;    /* data clusters */
   uint32_t used;        /* clusters the packed tree uses */
   uint32_t *fat;        /* clusters + 2 entries */

   sd_node *nodes;
   uint32_t node_count;
   uint32_t node_capacity;
   uint32_t *by_cluster; /* nodes with clusters, by first cluster */
   uint32_t by_cluster_count;
   uint32_t *by_path;    /* all nodes, by rel */

   sd_file_cache cache[FILE_CACHE];
   unsigned cache_next;

   /* Overlay: open addressing, key sector + 1 (0 is empty). */
   uint32_t *keys;
   uint32_t *slots;
   uint32_t table_size;
   uint32_t overlay_count;
   uint8_t **pages;
   uint32_t page_count;
   uint32_t page_capacity;

   wii_sd_rules *rules; /* NULL allows everything */
   wii_sd_change_fn change;
   void *change_ctx;
};

/* ---- Little-endian helpers ---------------------------------------------- */

static void
put16(uint8_t *p, uint32_t v)
{
   p[0] = (uint8_t) v;
   p[1] = (uint8_t) (v >> 8);
}

static void
put32(uint8_t *p, uint32_t v)
{
   p[0] = (uint8_t) v;
   p[1] = (uint8_t) (v >> 8);
   p[2] = (uint8_t) (v >> 16);
   p[3] = (uint8_t) (v >> 24);
}

static uint32_t
get16(const uint8_t *p)
{
   return (uint32_t) p[0] | ((uint32_t) p[1] << 8);
}

static uint32_t
get32(const uint8_t *p)
{
   return get16(p) | (get16(p + 2) << 16);
}

static char *
dup_string(const char *s)
{
   const size_t n = strlen(s) + 1u;
   char *copy = malloc(n);
   if (copy) {
      memcpy(copy, s, n);
   }
   return copy;
}

/* ---- Rules --------------------------------------------------------------- */

static wii_sd_access
access_to(const wii_sd *sd, const char *rel)
{
   return sd->rules ? wii_sd_rules_access(sd->rules, rel) : WII_SD_READ_WRITE;
}

static bool
visible(const wii_sd *sd, const char *rel, bool dir)
{
   if (!sd->rules) {
      return true;
   }
   return dir ? wii_sd_rules_shows_dir(sd->rules, rel)
              : (wii_sd_rules_access(sd->rules, rel) & WII_SD_READ) != 0;
}

const char *
wii_sd_change_name(wii_sd_change change)
{
   switch (change) {
   case WII_SD_WROTE:
      return "wrote";
   case WII_SD_MADE_DIR:
      return "made-folder";
   case WII_SD_REMOVED:
      return "removed";
   case WII_SD_REJECTED:
      return "rejected";
   case WII_SD_REJECTED_REMOVAL:
      return "rejected-removal";
   case WII_SD_KEPT:
      return "kept";
   case WII_SD_FAILED:
   default:
      return "failed";
   }
}

static void
report(const wii_sd *sd, wii_sd_change change, const char *rel)
{
   if (sd->change) {
      sd->change(sd->change_ctx, change, rel);
   }
}

/* ---- Folder walk ------------------------------------------------------- */

static uint32_t
add_node(wii_sd *sd, const char *rel, uint32_t parent, bool dir, uint32_t size)
{
   if (sd->node_count == sd->node_capacity) {
      const uint32_t capacity = sd->node_capacity ? sd->node_capacity * 2u : 64u;
      sd_node *nodes = realloc(sd->nodes, capacity * sizeof(*nodes));
      if (!nodes) {
         return NONE;
      }
      sd->nodes = nodes;
      sd->node_capacity = capacity;
   }
   sd_node *node = &sd->nodes[sd->node_count];
   memset(node, 0, sizeof(*node));
   node->rel = dup_string(rel);
   if (!node->rel) {
      return NONE;
   }
   const char *slash = strrchr(node->rel, '/');
   node->name = slash ? slash + 1 : node->rel;
   node->parent = parent;
   node->first_child = NONE;
   node->next_sibling = NONE;
   node->dir = dir;
   node->size = size;
   return sd->node_count++;
}

typedef struct name_entry
{
   char *name;
   uint32_t size;
   wii_nand_host_kind kind;
} name_entry;

typedef struct name_list
{
   name_entry *names;
   uint32_t count;
   uint32_t capacity;
   bool failed;
} name_list;

static bool
collect_name(void *ctx, const char *name, wii_nand_host_kind kind, uint32_t size)
{
   name_list *list = ctx;
   if ((kind != WII_NAND_HOST_FILE && kind != WII_NAND_HOST_DIR) ||
       strlen(name) > NAME_MAX_BYTES) {
      return true;
   }
   if (list->count == list->capacity) {
      const uint32_t capacity = list->capacity ? list->capacity * 2u : 16u;
      name_entry *names = realloc(list->names, capacity * sizeof(*names));
      if (!names) {
         list->failed = true;
         return false;
      }
      list->names = names;
      list->capacity = capacity;
   }
   name_entry *entry = &list->names[list->count];
   entry->kind = kind;
   entry->size = size;
   entry->name = dup_string(name);
   if (!entry->name) {
      list->failed = true;
      return false;
   }
   list->count++;
   return true;
}

static int
compare_names(const void *a, const void *b)
{
   return strcmp(((const name_entry *) a)->name, ((const name_entry *) b)->name);
}

static bool
join(char *out, size_t size, const char *a, const char *b)
{
   const int n = *a ? snprintf(out, size, "%s/%s", a, b) : snprintf(out, size, "%s", b);
   return n >= 0 && (size_t) n < size;
}

static bool
host_path(const wii_sd *sd, const char *rel, char *out, size_t size)
{
   const int n = *rel ? snprintf(out, size, "%s/%s", sd->root, rel)
                      : snprintf(out, size, "%s", sd->root);
   return n >= 0 && (size_t) n < size;
}

/* Add the children of directory node @p dir, then their subtrees. */
static bool
walk(wii_sd *sd, uint32_t dir, unsigned depth)
{
   char host[PATH_MAX_BYTES];
   char rel[PATH_MAX_BYTES];
   name_list list = { 0 };

   if (depth > MAX_DEPTH || !host_path(sd, sd->nodes[dir].rel, host, sizeof(host))) {
      return true;
   }
   (void) wii_nand_host_list_stat(host, collect_name, &list);
   if (list.count) {
      qsort(list.names, list.count, sizeof(*list.names), compare_names);
   }

   bool ok = !list.failed;
   uint32_t last = NONE;
   for (uint32_t i = 0; i < list.count && ok; i++) {
      const name_entry *entry = &list.names[i];
      char child_host[PATH_MAX_BYTES];
      if (!join(rel, sizeof(rel), sd->nodes[dir].rel, entry->name) ||
          !host_path(sd, rel, child_host, sizeof(child_host)) ||
          !visible(sd, rel, entry->kind == WII_NAND_HOST_DIR)) {
         continue;
      }
      const uint32_t child = add_node(sd, rel, dir, entry->kind == WII_NAND_HOST_DIR, entry->size);
      if (child == NONE) {
         ok = false;
         break;
      }
      if (last == NONE) {
         sd->nodes[dir].first_child = child;
      } else {
         sd->nodes[last].next_sibling = child;
      }
      last = child;
   }
   for (uint32_t i = 0; i < list.count; i++) {
      free(list.names[i].name);
   }
   free(list.names);

   /* Subtrees after the whole level, so a directory's children are adjacent
    * in the node array; nodes may move as the array grows. */
   for (uint32_t child = ok ? sd->nodes[dir].first_child : NONE; child != NONE && ok;
        child = sd->nodes[child].next_sibling) {
      if (sd->nodes[child].dir) {
         ok = walk(sd, child, depth + 1u);
      }
   }
   return ok;
}

/* ---- Directory entries ------------------------------------------------- */

static bool
short_char_ok(unsigned char c)
{
   return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("$%'-_@~`!(){}^#&", c);
}

/* Decode UTF-8 to UTF-16; invalid bytes become '_'. Returns the unit count,
 * or 0 if it does not fit. */
static uint32_t
utf8_to_utf16(const char *s, uint16_t *out, uint32_t capacity)
{
   uint32_t n = 0;
   const unsigned char *p = (const unsigned char *) s;
   while (*p) {
      uint32_t cp = '_';
      unsigned extra = 0;
      if (*p < 0x80u) {
         cp = *p;
      } else if ((*p & 0xE0u) == 0xC0u) {
         cp = *p & 0x1Fu;
         extra = 1;
      } else if ((*p & 0xF0u) == 0xE0u) {
         cp = *p & 0x0Fu;
         extra = 2;
      } else if ((*p & 0xF8u) == 0xF0u) {
         cp = *p & 0x07u;
         extra = 3;
      }
      p++;
      for (unsigned i = 0; i < extra; i++, p++) {
         if ((*p & 0xC0u) != 0x80u) {
            cp = '_';
            break;
         }
         cp = (cp << 6) | (*p & 0x3Fu);
      }
      if (cp >= 0x10000u) {
         if (n + 2u > capacity) {
            return 0;
         }
         cp -= 0x10000u;
         out[n++] = (uint16_t) (0xD800u | (cp >> 10));
         out[n++] = (uint16_t) (0xDC00u | (cp & 0x3FFu));
      } else {
         if (n + 1u > capacity) {
            return 0;
         }
         out[n++] = (uint16_t) cp;
      }
   }
   return n;
}

/* The name as an exact uppercase 8.3 short name, if it is one. */
static bool
exact_short_name(const char *name, uint8_t out[11])
{
   memset(out, ' ', 11);
   const char *dot = strchr(name, '.');
   const size_t base = dot ? (size_t) (dot - name) : strlen(name);
   const size_t ext = dot ? strlen(dot + 1) : 0;
   if (base == 0 || base > 8 || ext > 3 || (dot && (ext == 0 || strchr(dot + 1, '.')))) {
      return false;
   }
   for (size_t i = 0; i < base; i++) {
      if (!short_char_ok((unsigned char) name[i])) {
         return false;
      }
      out[i] = (uint8_t) name[i];
   }
   for (size_t i = 0; i < ext; i++) {
      if (!short_char_ok((unsigned char) dot[1 + i])) {
         return false;
      }
      out[8 + i] = (uint8_t) dot[1 + i];
   }
   return true;
}

static void
short_basis(const char *name, char base[9], char ext[4])
{
   const char *dot = strrchr(name, '.');
   if (dot == name) {
      dot = NULL;
   }
   size_t b = 0;
   for (const char *p = name; *p && (!dot || p < dot) && b < 8; p++) {
      unsigned char c = (unsigned char) *p;
      if (c >= 'a' && c <= 'z') {
         c = (unsigned char) (c - 'a' + 'A');
      }
      if (c == ' ' || c == '.') {
         continue;
      }
      base[b++] = short_char_ok(c) ? (char) c : '_';
   }
   base[b] = '\0';
   size_t e = 0;
   for (const char *p = dot ? dot + 1 : ""; *p && e < 3; p++) {
      unsigned char c = (unsigned char) *p;
      if (c >= 'a' && c <= 'z') {
         c = (unsigned char) (c - 'a' + 'A');
      }
      if (c == ' ' || c == '.') {
         continue;
      }
      ext[e++] = short_char_ok(c) ? (char) c : '_';
   }
   ext[e] = '\0';
   if (b == 0) {
      strcpy(base, "_");
   }
}

static uint8_t
lfn_checksum(const uint8_t name[11])
{
   uint8_t sum = 0;
   for (unsigned i = 0; i < 11; i++) {
      sum = (uint8_t) (((sum & 1u) << 7) + (sum >> 1) + name[i]);
   }
   return sum;
}

static void
put_short(uint8_t *e, const uint8_t name[11], uint8_t attr, uint32_t cluster, uint32_t size)
{
   memset(e, 0, 32);
   memcpy(e, name, 11);
   e[11] = attr;
   put16(e + 14, FAT_TIME);
   put16(e + 16, FAT_DATE);
   put16(e + 18, FAT_DATE);
   put16(e + 20, cluster >> 16);
   put16(e + 22, FAT_TIME);
   put16(e + 24, FAT_DATE);
   put16(e + 26, cluster & 0xFFFFu);
   put32(e + 28, size);
}

/* Entries a child takes: its long-name entries plus the short one. */
static uint32_t
entry_count(const char *name)
{
   uint8_t exact[11];
   uint16_t units[NAME_MAX_BYTES + 1];
   if (exact_short_name(name, exact)) {
      return 1;
   }
   const uint32_t n = utf8_to_utf16(name, units, NAME_MAX_BYTES);
   return (n + 12u) / 13u + 1u;
}

/* A short name unique among @p used (11 bytes each). */
static void
make_short(const char *name, const uint8_t *used, uint32_t used_count, uint8_t out[11])
{
   char base[9];
   char ext[4];
   short_basis(name, base, ext);
   for (uint32_t n = 1; n < 1000000u; n++) {
      char tail[9];
      snprintf(tail, sizeof(tail), "~%u", (unsigned) n);
      const size_t keep = 8u - strlen(tail) < strlen(base) ? 8u - strlen(tail) : strlen(base);
      memset(out, ' ', 11);
      memcpy(out, base, keep);
      memcpy(out + keep, tail, strlen(tail));
      memcpy(out + 8, ext, strlen(ext));
      bool clash = false;
      for (uint32_t i = 0; i < used_count && !clash; i++) {
         clash = memcmp(used + i * 11u, out, 11) == 0;
      }
      if (!clash) {
         return;
      }
   }
}

static bool
build_dir(wii_sd *sd, uint32_t index)
{
   sd_node *dir = &sd->nodes[index];
   uint32_t children = 0;
   for (uint32_t c = dir->first_child; c != NONE; c = sd->nodes[c].next_sibling) {
      children++;
   }
   dir->dirbytes = dir->clusters * CLUSTER_BYTES;
   dir->dirdata = calloc(1, dir->dirbytes);
   uint8_t *used = calloc(children ? children : 1u, 11);
   if (!dir->dirdata || !used) {
      free(used);
      return false;
   }

   uint8_t *e = dir->dirdata;
   if (index != 0) {
      uint8_t dot[11];
      memset(dot, ' ', 11);
      dot[0] = '.';
      put_short(e, dot, ATTR_DIR, dir->first, 0);
      e += 32;
      dot[1] = '.';
      const uint32_t parent = dir->parent == 0 ? 0u : sd->nodes[dir->parent].first;
      put_short(e, dot, ATTR_DIR, parent, 0);
      e += 32;
   }
   uint32_t used_count = 0;
   for (uint32_t c = dir->first_child; c != NONE; c = sd->nodes[c].next_sibling) {
      const sd_node *child = &sd->nodes[c];
      uint8_t short_name[11];
      bool exact = exact_short_name(child->name, short_name);
      for (uint32_t i = 0; exact && i < used_count; i++) {
         exact = memcmp(used + i * 11u, short_name, 11) != 0;
      }
      if (!exact) {
         uint16_t units[NAME_MAX_BYTES + 1];
         const uint32_t length = utf8_to_utf16(child->name, units, NAME_MAX_BYTES);
         make_short(child->name, used, used_count, short_name);
         const uint8_t sum = lfn_checksum(short_name);
         const uint32_t parts = (length + 12u) / 13u;
         static const uint8_t offsets[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
         for (uint32_t part = parts; part >= 1u; part--) {
            memset(e, 0, 32);
            e[0] = (uint8_t) (part | (part == parts ? 0x40u : 0u));
            e[11] = ATTR_LFN;
            e[13] = sum;
            for (unsigned k = 0; k < 13; k++) {
               const uint32_t u = (part - 1u) * 13u + k;
               const uint32_t value = u < length ? units[u] : (u == length ? 0u : 0xFFFFu);
               put16(e + offsets[k], value);
            }
            e += 32;
         }
      }
      memcpy(used + used_count * 11u, short_name, 11);
      used_count++;
      put_short(e, short_name, child->dir ? ATTR_DIR : ATTR_ARCHIVE, child->first,
                child->dir ? 0u : child->size);
      e += 32;
   }
   free(used);
   return true;
}

/* ---- Layout ------------------------------------------------------------ */

static uint32_t
dir_clusters(const wii_sd *sd, uint32_t index)
{
   uint32_t entries = index == 0 ? 0u : 2u;
   for (uint32_t c = sd->nodes[index].first_child; c != NONE; c = sd->nodes[c].next_sibling) {
      entries += entry_count(sd->nodes[c].name);
   }
   /* Room for an end marker and for the guest to add a few entries. */
   const uint64_t bytes = (uint64_t) (entries + 1u) * 32u;
   return (uint32_t) ((bytes + CLUSTER_BYTES - 1u) / CLUSTER_BYTES);
}

static void
geometry(wii_sd *sd, uint32_t card_sectors)
{
   sd->card_sectors = card_sectors;
   sd->total = card_sectors - PART_START;
   const uint64_t estimate = (uint64_t) (sd->total - RESERVED) / SPC + 2u;
   sd->fat_sectors = (uint32_t) ((estimate * 4u + SECTOR - 1u) / SECTOR);
   sd->data_start = RESERVED + FATS * sd->fat_sectors;
   sd->clusters = (sd->total - sd->data_start) / SPC;
   if (sd->clusters + 2u > sd->fat_sectors * (SECTOR / 4u)) {
      sd->clusters = sd->fat_sectors * (SECTOR / 4u) - 2u;
   }
}

static wii_sd *s_sort_sd; /* qsort has no context argument in C99 */

static int
by_cluster_order(const void *a, const void *b)
{
   const uint32_t x = s_sort_sd->nodes[*(const uint32_t *) a].first;
   const uint32_t y = s_sort_sd->nodes[*(const uint32_t *) b].first;
   return x < y ? -1 : x > y;
}

static int
by_path_order(const void *a, const void *b)
{
   return strcmp(s_sort_sd->nodes[*(const uint32_t *) a].rel,
                 s_sort_sd->nodes[*(const uint32_t *) b].rel);
}

static bool
layout(wii_sd *sd)
{
   uint64_t needed = 0;
   for (uint32_t i = 0; i < sd->node_count; i++) {
      sd_node *node = &sd->nodes[i];
      node->clusters = node->dir ? dir_clusters(sd, i)
                                 : (uint32_t) (((uint64_t) node->size + CLUSTER_BYTES - 1u) /
                                               CLUSTER_BYTES);
      needed += node->clusters;
   }

   /* 8 GiB, or twice what the folder needs, up to 32 GiB. */
   uint64_t card = MIN_CARD_SECTORS;
   while (card < MAX_CARD_SECTORS && needed * SPC * 2u > card) {
      card *= 2u;
   }
   geometry(sd, (uint32_t) card);
   if (needed > sd->clusters) {
      return false;
   }

   sd->fat = calloc(sd->clusters + 2u, sizeof(*sd->fat));
   if (!sd->fat) {
      return false;
   }
   sd->fat[0] = 0x0FFFFFF8u;
   sd->fat[1] = FAT_EOC;
   uint32_t next = ROOT_CLUSTER;
   for (uint32_t i = 0; i < sd->node_count; i++) {
      sd_node *node = &sd->nodes[i];
      if (node->clusters == 0) {
         continue;
      }
      node->first = next;
      for (uint32_t c = 0; c < node->clusters; c++) {
         sd->fat[next + c] = c + 1u < node->clusters ? next + c + 1u : FAT_EOC;
      }
      next += node->clusters;
   }
   sd->used = next - ROOT_CLUSTER;

   for (uint32_t i = 0; i < sd->node_count; i++) {
      if (sd->nodes[i].dir && !build_dir(sd, i)) {
         return false;
      }
   }

   sd->by_cluster = malloc(sd->node_count * sizeof(*sd->by_cluster));
   sd->by_path = malloc(sd->node_count * sizeof(*sd->by_path));
   if (!sd->by_cluster || !sd->by_path) {
      return false;
   }
   for (uint32_t i = 0; i < sd->node_count; i++) {
      sd->by_path[i] = i;
      if (sd->nodes[i].clusters) {
         sd->by_cluster[sd->by_cluster_count++] = i;
      }
   }
   s_sort_sd = sd;
   qsort(sd->by_cluster, sd->by_cluster_count, sizeof(uint32_t), by_cluster_order);
   qsort(sd->by_path, sd->node_count, sizeof(uint32_t), by_path_order);
   s_sort_sd = NULL;
   return true;
}

/* ---- Lifetime ---------------------------------------------------------- */

wii_sd *
wii_sd_open(const char *root)
{
   return wii_sd_open_rules(root, NULL);
}

void
wii_sd_set_change_fn(wii_sd *sd, wii_sd_change_fn fn, void *ctx)
{
   if (sd) {
      sd->change = fn;
      sd->change_ctx = ctx;
   }
}

wii_sd *
wii_sd_open_rules(const char *root, const wii_sd_rules *rules)
{
   wii_sd *sd = calloc(1, sizeof(*sd));
   if (!sd) {
      return NULL;
   }
   if (rules) {
      sd->rules = malloc(sizeof(*sd->rules));
      if (!sd->rules) {
         free(sd);
         return NULL;
      }
      *sd->rules = *rules;
   }
   for (unsigned i = 0; i < FILE_CACHE; i++) {
      sd->cache[i].node = NONE;
   }
   bool ok = add_node(sd, "", NONE, true, 0) == 0;
   if (ok && root) {
      sd->root = dup_string(root);
      if (!sd->root) {
         ok = false;
      } else {
         /* Drop trailing slashes so joined paths stay clean. */
         size_t n = strlen(sd->root);
         while (n > 1u && sd->root[n - 1u] == '/') {
            sd->root[--n] = '\0';
         }
         if (wii_nand_host_stat(sd->root, NULL) == WII_NAND_HOST_MISSING) {
            (void) wii_nand_host_mkdir(sd->root);
         }
         ok = wii_nand_host_stat(sd->root, NULL) == WII_NAND_HOST_DIR && walk(sd, 0, 0);
      }
   }
   if (!ok || !layout(sd)) {
      wii_sd_close(sd);
      return NULL;
   }
   return sd;
}

void
wii_sd_close(wii_sd *sd)
{
   if (!sd) {
      return;
   }
   for (unsigned i = 0; i < FILE_CACHE; i++) {
      if (sd->cache[i].file) {
         fclose(sd->cache[i].file);
      }
   }
   for (uint32_t i = 0; i < sd->node_count; i++) {
      free(sd->nodes[i].rel);
      free(sd->nodes[i].dirdata);
   }
   for (uint32_t i = 0; i < sd->page_count; i++) {
      free(sd->pages[i]);
   }
   free(sd->pages);
   free(sd->keys);
   free(sd->slots);
   free(sd->nodes);
   free(sd->by_cluster);
   free(sd->by_path);
   free(sd->fat);
   free(sd->root);
   free(sd->rules);
   free(sd);
}

uint32_t
wii_sd_sectors(const wii_sd *sd)
{
   return sd ? sd->card_sectors : 0u;
}

bool
wii_sd_dirty(const wii_sd *sd)
{
   return sd && sd->overlay_count > 0;
}

/* ---- Original contents ------------------------------------------------- */

static const sd_node *
node_at_cluster(const wii_sd *sd, uint32_t cluster)
{
   uint32_t lo = 0;
   uint32_t hi = sd->by_cluster_count;
   while (lo < hi) {
      const uint32_t mid = lo + (hi - lo) / 2u;
      const sd_node *node = &sd->nodes[sd->by_cluster[mid]];
      if (cluster < node->first) {
         hi = mid;
      } else if (cluster >= node->first + node->clusters) {
         lo = mid + 1u;
      } else {
         return node;
      }
   }
   return NULL;
}

static FILE *
open_cached(wii_sd *sd, const sd_node *node)
{
   const uint32_t index = (uint32_t) (node - sd->nodes);
   for (unsigned i = 0; i < FILE_CACHE; i++) {
      if (sd->cache[i].file && sd->cache[i].node == index) {
         return sd->cache[i].file;
      }
   }
   char host[PATH_MAX_BYTES];
   if (!host_path(sd, node->rel, host, sizeof(host))) {
      return NULL;
   }
   FILE *file = fopen(host, "rb");
   if (!file) {
      return NULL;
   }
   sd_file_cache *slot = &sd->cache[sd->cache_next];
   sd->cache_next = (sd->cache_next + 1u) % FILE_CACHE;
   if (slot->file) {
      fclose(slot->file);
   }
   slot->file = file;
   slot->node = index;
   return file;
}

static void
boot_sector(const wii_sd *sd, uint8_t *b)
{
   b[0] = 0xEB;
   b[1] = 0x58;
   b[2] = 0x90;
   memcpy(b + 3, "TUCUXI  ", 8);
   put16(b + 11, SECTOR);
   b[13] = (uint8_t) SPC;
   put16(b + 14, RESERVED);
   b[16] = (uint8_t) FATS;
   b[21] = 0xF8;
   put16(b + 24, 63);
   put16(b + 26, 255);
   put32(b + 28, PART_START);
   put32(b + 32, sd->total);
   put32(b + 36, sd->fat_sectors);
   put32(b + 44, ROOT_CLUSTER);
   put16(b + 48, 1);
   put16(b + 50, 6);
   b[64] = 0x80;
   b[66] = 0x29;
   put32(b + 67, 0x5D0C0001u);
   memcpy(b + 71, "NO NAME    ", 11);
   memcpy(b + 82, "FAT32   ", 8);
   b[510] = 0x55;
   b[511] = 0xAA;
}

static void
base_sector(wii_sd *sd, uint32_t sector, uint8_t *b)
{
   memset(b, 0, SECTOR);
   if (sector == 0) {
      uint8_t *entry = b + 0x1BE;
      entry[1] = 0xFE;
      entry[2] = 0xFF;
      entry[3] = 0xFF;
      entry[4] = 0x0C; /* FAT32 with LBA */
      entry[5] = 0xFE;
      entry[6] = 0xFF;
      entry[7] = 0xFF;
      put32(entry + 8, PART_START);
      put32(entry + 12, sd->total);
      b[510] = 0x55;
      b[511] = 0xAA;
      return;
   }
   if (sector < PART_START) {
      return;
   }
   const uint32_t rel = sector - PART_START;
   if (rel == 0 || rel == 6) {
      boot_sector(sd, b);
      return;
   }
   if (rel == 1 || rel == 7) {
      put32(b, 0x41615252u);
      put32(b + 484, 0x61417272u);
      put32(b + 488, sd->clusters - sd->used);
      put32(b + 492, ROOT_CLUSTER + sd->used);
      b[510] = 0x55;
      b[511] = 0xAA;
      return;
   }
   if (rel < RESERVED) {
      return;
   }
   if (rel < sd->data_start) {
      const uint32_t first = ((rel - RESERVED) % sd->fat_sectors) * (SECTOR / 4u);
      for (uint32_t i = 0; i < SECTOR / 4u; i++) {
         if (first + i < sd->clusters + 2u) {
            put32(b + i * 4u, sd->fat[first + i]);
         }
      }
      return;
   }
   const uint32_t cluster = (rel - sd->data_start) / SPC + 2u;
   const sd_node *node = node_at_cluster(sd, cluster);
   if (!node) {
      return;
   }
   const uint64_t offset = ((uint64_t) (cluster - node->first) * SPC +
                            (rel - sd->data_start) % SPC) *
                           SECTOR;
   if (node->dir) {
      if (offset < node->dirbytes) {
         memcpy(b, node->dirdata + offset, SECTOR);
      }
      return;
   }
   if (offset >= node->size) {
      return;
   }
   FILE *file = open_cached(sd, node);
   if (file && fseek(file, (long) offset, SEEK_SET) == 0) {
      (void) fread(b, 1, SECTOR, file);
   }
}

/* ---- Overlay ----------------------------------------------------------- */

static uint32_t
hash(uint32_t key, uint32_t size)
{
   key ^= key >> 16;
   key *= 0x45D9F3Bu;
   key ^= key >> 16;
   return key & (size - 1u);
}

static uint8_t *
overlay_find(const wii_sd *sd, uint32_t sector)
{
   if (!sd->table_size) {
      return NULL;
   }
   const uint32_t key = sector + 1u;
   for (uint32_t i = hash(key, sd->table_size);; i = (i + 1u) & (sd->table_size - 1u)) {
      if (sd->keys[i] == 0) {
         return NULL;
      }
      if (sd->keys[i] == key) {
         const uint32_t slot = sd->slots[i];
         return sd->pages[slot / OVERLAY_PAGE] + (slot % OVERLAY_PAGE) * SECTOR;
      }
   }
}

static bool
overlay_grow(wii_sd *sd)
{
   const uint32_t size = sd->table_size ? sd->table_size * 2u : 1024u;
   uint32_t *keys = calloc(size, sizeof(*keys));
   uint32_t *slots = calloc(size, sizeof(*slots));
   if (!keys || !slots) {
      free(keys);
      free(slots);
      return false;
   }
   for (uint32_t i = 0; i < sd->table_size; i++) {
      if (sd->keys[i]) {
         uint32_t j = hash(sd->keys[i], size);
         while (keys[j]) {
            j = (j + 1u) & (size - 1u);
         }
         keys[j] = sd->keys[i];
         slots[j] = sd->slots[i];
      }
   }
   free(sd->keys);
   free(sd->slots);
   sd->keys = keys;
   sd->slots = slots;
   sd->table_size = size;
   return true;
}

static uint8_t *
overlay_insert(wii_sd *sd, uint32_t sector)
{
   uint8_t *existing = overlay_find(sd, sector);
   if (existing) {
      return existing;
   }
   if ((sd->overlay_count + 1u) * 2u > sd->table_size && !overlay_grow(sd)) {
      return NULL;
   }
   const uint32_t slot = sd->overlay_count;
   if (slot / OVERLAY_PAGE >= sd->page_count) {
      if (sd->page_count == sd->page_capacity) {
         const uint32_t capacity = sd->page_capacity ? sd->page_capacity * 2u : 16u;
         uint8_t **pages = realloc(sd->pages, capacity * sizeof(*pages));
         if (!pages) {
            return NULL;
         }
         sd->pages = pages;
         sd->page_capacity = capacity;
      }
      sd->pages[sd->page_count] = malloc(OVERLAY_PAGE * SECTOR);
      if (!sd->pages[sd->page_count]) {
         return NULL;
      }
      sd->page_count++;
   }
   const uint32_t key = sector + 1u;
   uint32_t i = hash(key, sd->table_size);
   while (sd->keys[i]) {
      i = (i + 1u) & (sd->table_size - 1u);
   }
   sd->keys[i] = key;
   sd->slots[i] = slot;
   sd->overlay_count++;
   return sd->pages[slot / OVERLAY_PAGE] + (slot % OVERLAY_PAGE) * SECTOR;
}

/* ---- Guest access ------------------------------------------------------ */

bool
wii_sd_read(wii_sd *sd, uint32_t sector, uint32_t count, void *data)
{
   if (!sd || !data || sector > sd->card_sectors || count > sd->card_sectors - sector) {
      return false;
   }
   uint8_t *out = data;
   for (uint32_t i = 0; i < count; i++, out += SECTOR) {
      const uint8_t *written = overlay_find(sd, sector + i);
      if (written) {
         memcpy(out, written, SECTOR);
      } else {
         base_sector(sd, sector + i, out);
      }
   }
   return true;
}

bool
wii_sd_write(wii_sd *sd, uint32_t sector, uint32_t count, const void *data)
{
   if (!sd || !data || sector > sd->card_sectors || count > sd->card_sectors - sector) {
      return false;
   }
   const uint8_t *in = data;
   for (uint32_t i = 0; i < count; i++, in += SECTOR) {
      uint8_t *slot = overlay_insert(sd, sector + i);
      if (!slot) {
         return false;
      }
      memcpy(slot, in, SECTOR);
   }
   return true;
}

/* ---- Lookups ----------------------------------------------------------- */

static sd_node *
find_path(wii_sd *sd, const char *rel)
{
   uint32_t lo = 0;
   uint32_t hi = sd->node_count;
   while (lo < hi) {
      const uint32_t mid = lo + (hi - lo) / 2u;
      const int order = strcmp(rel, sd->nodes[sd->by_path[mid]].rel);
      if (order == 0) {
         return &sd->nodes[sd->by_path[mid]];
      }
      if (order < 0) {
         hi = mid;
      } else {
         lo = mid + 1u;
      }
   }
   return NULL;
}

uint32_t
wii_sd_file_sector(const wii_sd *sd, const char *path)
{
   if (!sd || !path) {
      return 0;
   }
   const sd_node *node = find_path((wii_sd *) sd, path);
   if (!node || node->dir || node->clusters == 0) {
      return 0;
   }
   return PART_START + sd->data_start + (node->first - 2u) * SPC;
}

/* ---- Sync -------------------------------------------------------------- */

typedef struct sd_pending
{
   char *temp;
   char *final;
} sd_pending;

typedef struct sd_sync
{
   wii_sd *sd;
   uint32_t *fat; /* the card's FAT as the guest left it */
   wii_sd_sync_stats stats;
   sd_pending *pending;
   uint32_t pending_count;
   uint32_t pending_capacity;
   uint8_t *cluster; /* one cluster of scratch */
} sd_sync;

static uint32_t
cluster_sector(const wii_sd *sd, uint32_t cluster)
{
   return PART_START + sd->data_start + (cluster - 2u) * SPC;
}

static bool
valid_cluster(const wii_sd *sd, uint32_t cluster)
{
   return cluster >= 2u && cluster < sd->clusters + 2u;
}

/* The chain from @p first, at most @p limit clusters; 0 if it is broken. */
static uint32_t
chain_length(const sd_sync *sync, uint32_t first, uint32_t limit)
{
   uint32_t n = 0;
   for (uint32_t c = first; valid_cluster(sync->sd, c) && n < limit; c = sync->fat[c] & FAT_MASK) {
      n++;
      if ((sync->fat[c] & FAT_MASK) >= 0x0FFFFFF8u) {
         return n;
      }
   }
   return 0;
}

/* True if the file still has exactly the clusters and bytes it was built
 * with: same size, same run of clusters, and nothing else written to them. A
 * FAT driver writes back whole cache pages, so a file beside a new one can
 * have been written with what it already held. */
static bool
file_unchanged(const sd_sync *sync, const sd_node *node, uint32_t first, uint32_t size)
{
   if (!node || node->dir || node->size != size) {
      return false;
   }
   if (size == 0) {
      return true;
   }
   if (node->first != first) {
      return false;
   }
   wii_sd *sd = sync->sd;
   for (uint32_t c = 0; c < node->clusters; c++) {
      const uint32_t expect = c + 1u < node->clusters ? first + c + 1u : FAT_EOC;
      const uint32_t value = sync->fat[first + c] & FAT_MASK;
      if (c + 1u < node->clusters ? value != expect : value < 0x0FFFFFF8u) {
         return false;
      }
   }
   const uint32_t start = cluster_sector(sd, first);
   for (uint32_t s = 0; (uint64_t) s * SECTOR < size; s++) {
      const uint8_t *written = overlay_find(sd, start + s);
      if (written) {
         uint8_t original[SECTOR];
         const uint32_t left = size - s * SECTOR;
         base_sector(sd, start + s, original);
         if (memcmp(written, original, left < SECTOR ? left : SECTOR) != 0) {
            return false;
         }
      }
   }
   return true;
}

static bool
add_pending(sd_sync *sync, const char *temp, const char *final)
{
   if (sync->pending_count == sync->pending_capacity) {
      const uint32_t capacity = sync->pending_capacity ? sync->pending_capacity * 2u : 16u;
      sd_pending *pending = realloc(sync->pending, capacity * sizeof(*pending));
      if (!pending) {
         return false;
      }
      sync->pending = pending;
      sync->pending_capacity = capacity;
   }
   sd_pending *p = &sync->pending[sync->pending_count];
   p->temp = dup_string(temp);
   p->final = dup_string(final);
   if (!p->temp || !p->final) {
      free(p->temp);
      free(p->final);
      return false;
   }
   sync->pending_count++;
   return true;
}

/* Copy a file's chain to a temporary host file, renamed into place later. */
static bool
export_file(sd_sync *sync, const char *rel, uint32_t first, uint32_t size)
{
   wii_sd *sd = sync->sd;
   char final[PATH_MAX_BYTES];
   char temp[PATH_MAX_BYTES + 16];
   if (!host_path(sd, rel, final, sizeof(final)) ||
       snprintf(temp, sizeof(temp), "%s.tucuxi-new", final) >= (int) sizeof(temp)) {
      return false;
   }
   FILE *file = fopen(temp, "wb");
   if (!file) {
      return false;
   }
   bool ok = true;
   uint32_t left = size;
   uint32_t c = first;
   while (left > 0 && ok) {
      if (!valid_cluster(sd, c)) {
         ok = false;
         break;
      }
      const uint32_t chunk = left < CLUSTER_BYTES ? left : CLUSTER_BYTES;
      ok = wii_sd_read(sd, cluster_sector(sd, c), SPC, sync->cluster) &&
           fwrite(sync->cluster, 1, chunk, file) == chunk;
      left -= chunk;
      c = sync->fat[c] & FAT_MASK;
   }
   ok = fclose(file) == 0 && ok;
   if (!ok) {
      (void) wii_nand_host_remove(temp);
      return false;
   }
   return add_pending(sync, temp, final);
}

/* Name of a short entry, with the NT lowercase flags applied. */
static void
short_entry_name(const uint8_t *e, char *out)
{
   size_t n = 0;
   for (unsigned i = 0; i < 8 && e[i] != ' '; i++) {
      char c = (char) (i == 0 && e[0] == 0x05 ? 0xE5 : e[i]);
      out[n++] = (e[12] & 0x08u) && c >= 'A' && c <= 'Z' ? (char) (c - 'A' + 'a') : c;
   }
   if (e[8] != ' ') {
      out[n++] = '.';
      for (unsigned i = 8; i < 11 && e[i] != ' '; i++) {
         const char c = (char) e[i];
         out[n++] = (e[12] & 0x10u) && c >= 'A' && c <= 'Z' ? (char) (c - 'A' + 'a') : c;
      }
   }
   out[n] = '\0';
}

static size_t
utf16_to_utf8(const uint16_t *units, uint32_t count, char *out, size_t capacity)
{
   size_t n = 0;
   for (uint32_t i = 0; i < count; i++) {
      uint32_t cp = units[i];
      if (cp >= 0xD800u && cp < 0xDC00u && i + 1u < count && units[i + 1] >= 0xDC00u &&
          units[i + 1] < 0xE000u) {
         cp = 0x10000u + ((cp - 0xD800u) << 10) + (units[++i] - 0xDC00u);
      }
      char bytes[4];
      size_t k = 0;
      if (cp < 0x80u) {
         bytes[k++] = (char) cp;
      } else if (cp < 0x800u) {
         bytes[k++] = (char) (0xC0u | (cp >> 6));
         bytes[k++] = (char) (0x80u | (cp & 0x3Fu));
      } else if (cp < 0x10000u) {
         bytes[k++] = (char) (0xE0u | (cp >> 12));
         bytes[k++] = (char) (0x80u | ((cp >> 6) & 0x3Fu));
         bytes[k++] = (char) (0x80u | (cp & 0x3Fu));
      } else {
         bytes[k++] = (char) (0xF0u | (cp >> 18));
         bytes[k++] = (char) (0x80u | ((cp >> 12) & 0x3Fu));
         bytes[k++] = (char) (0x80u | ((cp >> 6) & 0x3Fu));
         bytes[k++] = (char) (0x80u | (cp & 0x3Fu));
      }
      if (n + k + 1u > capacity) {
         return 0;
      }
      memcpy(out + n, bytes, k);
      n += k;
   }
   out[n] = '\0';
   return n;
}

static bool
safe_name(const char *name)
{
   return *name && strcmp(name, ".") != 0 && strcmp(name, "..") != 0 &&
          !strpbrk(name, "/\\:*?\"<>|");
}

static void
reject(sd_sync *sync, const char *rel)
{
   sync->stats.rejected++;
   report(sync->sd, WII_SD_REJECTED, rel);
}

static void
fail(sd_sync *sync, const char *rel)
{
   sync->stats.failures++;
   report(sync->sd, WII_SD_FAILED, rel);
}

/* True if the guest may save the new or changed file @p rel. Where it cannot
 * read, a file it cannot see must not be replaced. */
static bool
may_write(const sd_sync *sync, const char *rel)
{
   const wii_sd_access access = access_to(sync->sd, rel);
   char host[PATH_MAX_BYTES];
   if (!(access & WII_SD_WRITE)) {
      return false;
   }
   return (access & WII_SD_READ) || !host_path(sync->sd, rel, host, sizeof(host)) ||
          wii_nand_host_stat(host, NULL) == WII_NAND_HOST_MISSING;
}

static void
sync_dir(sd_sync *sync, uint32_t first, const char *rel, unsigned depth)
{
   wii_sd *sd = sync->sd;
   const uint32_t length = chain_length(sync, first, sd->clusters);
   if (length == 0 || depth > MAX_DEPTH) {
      sync->stats.failures++;
      return;
   }
   uint8_t *data = malloc((size_t) length * CLUSTER_BYTES);
   if (!data) {
      sync->stats.failures++;
      return;
   }
   uint32_t c = first;
   for (uint32_t i = 0; i < length; i++) {
      (void) wii_sd_read(sd, cluster_sector(sd, c), SPC, data + (size_t) i * CLUSTER_BYTES);
      c = sync->fat[c] & FAT_MASK;
   }

   uint16_t lfn[20 * 13];
   uint32_t lfn_parts = 0;
   uint8_t lfn_sum = 0;
   bool lfn_ok = false;
   for (size_t off = 0; off + 32u <= (size_t) length * CLUSTER_BYTES; off += 32u) {
      const uint8_t *e = data + off;
      if (e[0] == 0) {
         break;
      }
      if (e[0] == 0xE5) {
         lfn_ok = false;
         continue;
      }
      if ((e[11] & 0x3Fu) == ATTR_LFN) {
         const uint32_t order = e[0] & 0x1Fu;
         if (e[0] & 0x40u) {
            lfn_parts = order;
            lfn_sum = e[13];
            lfn_ok = order >= 1u && order <= 20u;
            if (lfn_ok) {
               memset(lfn, 0xFF, sizeof(lfn));
            }
         } else if (!lfn_ok || e[13] != lfn_sum) {
            lfn_ok = false;
         }
         if (lfn_ok && order >= 1u && order <= lfn_parts) {
            static const uint8_t offsets[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
            for (unsigned k = 0; k < 13; k++) {
               lfn[(order - 1u) * 13u + k] = (uint16_t) get16(e + offsets[k]);
            }
         }
         continue;
      }
      const bool long_ok = lfn_ok && lfn_checksum(e) == lfn_sum;
      lfn_ok = false;
      if (e[11] & ATTR_VOLUME) {
         continue;
      }
      char name[NAME_MAX_BYTES * 3 + 1];
      if (long_ok) {
         uint32_t count = 0;
         while (count < lfn_parts * 13u && lfn[count] != 0 && lfn[count] != 0xFFFFu) {
            count++;
         }
         if (!utf16_to_utf8(lfn, count, name, sizeof(name))) {
            short_entry_name(e, name);
         }
      } else {
         short_entry_name(e, name);
      }
      if (!safe_name(name)) {
         continue;
      }
      char child[PATH_MAX_BYTES];
      if (!join(child, sizeof(child), rel, name)) {
         sync->stats.failures++;
         continue;
      }
      const uint32_t cluster = (get16(e + 20) << 16) | get16(e + 26);
      sd_node *orig = find_path(sd, child);
      if (e[11] & ATTR_DIR) {
         char host[PATH_MAX_BYTES];
         if (!orig || !orig->dir) {
            if (!(access_to(sd, child) & WII_SD_WRITE)) {
               reject(sync, child);
               continue;
            }
            if (host_path(sd, child, host, sizeof(host)) && wii_nand_host_mkdir(host)) {
               sync->stats.dirs_created++;
               report(sd, WII_SD_MADE_DIR, child);
            } else if (!(host_path(sd, child, host, sizeof(host)) &&
                         wii_nand_host_stat(host, NULL) == WII_NAND_HOST_DIR)) {
               fail(sync, child);
               continue;
            }
         }
         if (orig) {
            orig->seen = orig->dir;
         }
         if (valid_cluster(sd, cluster)) {
            sync_dir(sync, cluster, child, depth + 1u);
         }
         continue;
      }
      const uint32_t size = get32(e + 28);
      if (file_unchanged(sync, orig, cluster, size)) {
         orig->seen = true;
         continue;
      }
      if (!may_write(sync, child)) {
         reject(sync, child);
         if (orig) {
            orig->seen = true;
         }
         continue;
      }
      if (export_file(sync, child, cluster, size)) {
         sync->stats.files_written++;
         report(sd, WII_SD_WROTE, child);
         if (orig && !orig->dir) {
            orig->seen = true; /* replaced, not removed */
         }
      } else {
         fail(sync, child);
      }
   }
   free(data);
}

bool
wii_sd_sync(wii_sd *sd, wii_sd_sync_stats *stats)
{
   sd_sync sync;
   memset(&sync, 0, sizeof(sync));
   sync.sd = sd;
   if (stats) {
      memset(stats, 0, sizeof(*stats));
   }
   if (!sd || !sd->root || sd->overlay_count == 0) {
      return true;
   }

   sync.fat = malloc((size_t) sd->fat_sectors * SECTOR);
   sync.cluster = malloc(CLUSTER_BYTES);
   if (!sync.fat || !sync.cluster ||
       !wii_sd_read(sd, PART_START + RESERVED, sd->fat_sectors, sync.fat)) {
      free(sync.fat);
      free(sync.cluster);
      if (stats) {
         stats->failures = 1;
      }
      return false;
   }
   /* The FAT is little-endian on the card. */
   for (uint32_t i = 0; i < sd->fat_sectors * (SECTOR / 4u); i++) {
      sync.fat[i] = get32((const uint8_t *) &sync.fat[i]);
   }
   for (uint32_t i = 0; i < sd->node_count; i++) {
      sd->nodes[i].seen = false;
   }
   sd->nodes[0].seen = true;

   uint8_t boot[SECTOR];
   (void) wii_sd_read(sd, PART_START, 1, boot);
   const uint32_t root_cluster = get32(boot + 44);
   sync_dir(&sync, valid_cluster(sd, root_cluster) ? root_cluster : ROOT_CLUSTER, "", 0);

   /* Remove what the guest deleted, children before their directories; not
    * if a write was rejected, which may have been its only other copy. */
   const bool hold = sync.stats.rejected > 0;
   for (uint32_t i = sd->node_count; i-- > 1u;) {
      const sd_node *node = &sd->nodes[i];
      char host[PATH_MAX_BYTES];
      if (node->seen || !host_path(sd, node->rel, host, sizeof(host))) {
         continue;
      }
      if (!(access_to(sd, node->rel) & WII_SD_WRITE)) {
         sync.stats.rejected++;
         report(sd, WII_SD_REJECTED_REMOVAL, node->rel);
         continue;
      }
      if (hold) {
         sync.stats.kept++;
         report(sd, WII_SD_KEPT, node->rel);
         continue;
      }
      /* Opened for reading while the guest ran; Windows-like hosts and the
       * Wii U refuse to delete an open file. */
      for (unsigned k = 0; k < FILE_CACHE; k++) {
         if (sd->cache[k].file && sd->cache[k].node == i) {
            fclose(sd->cache[k].file);
            sd->cache[k].file = NULL;
            sd->cache[k].node = NONE;
         }
      }
      if (node->dir ? wii_nand_host_rmdir(host) : wii_nand_host_remove(host)) {
         sync.stats.removed++;
         report(sd, WII_SD_REMOVED, node->rel);
      } else {
         fail(&sync, node->rel);
      }
   }

   /* Put the new contents in place. */
   for (unsigned k = 0; k < FILE_CACHE; k++) {
      if (sd->cache[k].file) {
         fclose(sd->cache[k].file);
         sd->cache[k].file = NULL;
         sd->cache[k].node = NONE;
      }
   }
   for (uint32_t i = 0; i < sync.pending_count; i++) {
      const sd_pending *p = &sync.pending[i];
      if (wii_nand_host_stat(p->final, NULL) == WII_NAND_HOST_FILE) {
         (void) wii_nand_host_remove(p->final);
      }
      if (!wii_nand_host_rename(p->temp, p->final)) {
         sync.stats.failures++;
         (void) wii_nand_host_remove(p->temp);
      }
      free(p->temp);
      free(p->final);
   }
   free(sync.pending);
   free(sync.fat);
   free(sync.cluster);
   if (stats) {
      *stats = sync.stats;
   }
   return sync.stats.failures == 0;
}
