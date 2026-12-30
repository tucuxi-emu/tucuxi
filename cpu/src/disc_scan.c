/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "wii/disc_scan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "nand_host.h"

#define PATH_MAX_LENGTH 512u

typedef struct scan_state
{
   const char *root;
   const char *folder; /* below the root, or NULL for the root itself */
   wii_disc_file *files;
   unsigned max;
   unsigned count;
} scan_state;

const char *
wii_disc_region_name(uint32_t region)
{
   static const char *const names[] = { "Japan", "America", "Europe", "", "Korea" };
   return region < sizeof(names) / sizeof(names[0]) ? names[region] : "";
}

/* `text` without spaces at its end and without the game's ID in brackets. */
static size_t
length_without_id(const char *text, size_t length, const char *id)
{
   const size_t id_length = strlen(id);
   while (length > 0 && text[length - 1u] == ' ') {
      length--;
   }
   if (id_length > 0 && length > id_length + 2u && text[length - 1u] == ']' &&
       text[length - id_length - 2u] == '[' &&
       strncasecmp(text + length - id_length - 1u, id, id_length) == 0) {
      length -= id_length + 2u;
      while (length > 0 && text[length - 1u] == ' ') {
         length--;
      }
   }
   return length;
}

/* Files called only `ABCD01.wbfs` have the game's name in their folder's. */
static void
choose_name(wii_disc_file *found, const char *folder, const char *file)
{
   const char *id = found->info.id;
   const char *end = strrchr(file, '.');
   size_t length = end ? (size_t) (end - file) : strlen(file);
   if (length > 6u && strncasecmp(file + length - 6u, ".part0", 6) == 0) {
      length -= 6u;
   }
   const char *from = file;
   if (id[0] != '\0' && length == strlen(id) && strncasecmp(file, id, length) == 0) {
      from = folder ? folder : found->info.name;
      length = strlen(from);
      if (folder && length == strlen(id) && strcasecmp(folder, id) == 0) {
         from = found->info.name;
         length = strlen(from);
      }
   }
   length = length_without_id(from, length, id);
   snprintf(found->name, sizeof(found->name), "%.*s", (int) length, from);
}

static bool
scan_file(scan_state *state, const char *name)
{
   if (!wii_disc_is_image_name(name)) {
      return true;
   }
   if (state->count == state->max) {
      return false;
   }
   wii_disc_file *found = &state->files[state->count];
   char path[PATH_MAX_LENGTH];
   memset(found, 0, sizeof(*found));
   const int below = snprintf(found->path, sizeof(found->path), "%s%s%s",
                              state->folder ? state->folder : "", state->folder ? "/" : "", name);
   const int whole = snprintf(path, sizeof(path), "%s/%s", state->root, found->path);
   if (below < 0 || (size_t) below >= sizeof(found->path) || whole < 0 ||
       (size_t) whole >= sizeof(path) || wii_nand_host_stat(path, NULL) != WII_NAND_HOST_FILE) {
      return true;
   }
   wii_disc disc;
   found->result = wii_disc_open(&disc, path);
   if (disc.parts > 0) {
      found->bytes = disc.end[disc.parts - 1u];
   }
   if (found->result == WII_DISC_OK) {
      found->result = wii_disc_read_info(&disc, &found->info);
   }
   wii_disc_close(&disc);
   choose_name(found, state->folder, name);
   state->count++;
   return true;
}

/* In a game's own folder. */
static bool
scan_inside(void *ctx, const char *name)
{
   return scan_file(ctx, name);
}

static bool
scan_entry(void *ctx, const char *name)
{
   scan_state *state = ctx;
   char path[PATH_MAX_LENGTH];
   const int length = snprintf(path, sizeof(path), "%s/%s", state->root, name);
   if (name[0] == '.' || length < 0 || (size_t) length >= sizeof(path)) {
      return true;
   }
   if (wii_nand_host_stat(path, NULL) != WII_NAND_HOST_DIR) {
      return scan_file(state, name);
   }
   scan_state inside = *state;
   inside.folder = name;
   (void) wii_nand_host_list(path, scan_inside, &inside);
   state->count = inside.count;
   return state->count < state->max;
}

static int
compare_files(const void *a, const void *b)
{
   const wii_disc_file *left = a;
   const wii_disc_file *right = b;
   const int by_name = strcasecmp(left->name, right->name);
   return by_name != 0 ? by_name : strcmp(left->path, right->path);
}

unsigned
wii_disc_scan(const char *folder, wii_disc_file *files, unsigned max)
{
   if (!folder || !files || max == 0) {
      return 0;
   }
   scan_state state = { folder, NULL, files, max, 0 };
   (void) wii_nand_host_list(folder, scan_entry, &state);
   qsort(files, state.count, sizeof(files[0]), compare_files);
   return state.count;
}
