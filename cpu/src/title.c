/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/title.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "wii/channel_icon.h"

/** Titles bought in the Wii Shop: WiiWare and Virtual Console. */
#define DOWNLOADED_TITLES 0x00010001u

/* TMD fields (WiiBrew "Title metadata"). */
#define TMD_COUNT        0x1DEu
#define TMD_BOOT         0x1E0u
#define TMD_CONTENTS     0x1E4u
#define TMD_CONTENT_SIZE 0x24u
#define TMD_SHARED       0x8000u

/* The banner in a channel's content 0 (WiiBrew "Opening.bnr"): 0x80 bytes,
 * then the IMET header, whose names are UTF-16 in ten languages of two
 * 21-character lines each. */
#define IMET_AT       0x80u
#define IMET_NAMES    0x1Cu
#define IMET_LANGUAGE 10u
#define IMET_LINE     21u
#define IMET_NAME     (2u * IMET_LINE * 2u)
#define IMET_ENGLISH  1u

static uint32_t
load_be16(const uint8_t *p)
{
   return ((uint32_t) p[0] << 8) | p[1];
}

static uint32_t
load_be32(const uint8_t *p)
{
   return (load_be16(p) << 16) | load_be16(p + 2);
}

/* Exactly eight hex digits at @p text; false otherwise. */
static bool
read_hex32(const char *text, uint32_t *value)
{
   uint32_t result = 0;
   for (unsigned i = 0; i < 8u; i++) {
      const char c = text[i];
      uint32_t digit;
      if (c >= '0' && c <= '9') {
         digit = (uint32_t) (c - '0');
      } else if (c >= 'a' && c <= 'f') {
         digit = (uint32_t) (c - 'a') + 10u;
      } else if (c >= 'A' && c <= 'F') {
         digit = (uint32_t) (c - 'A') + 10u;
      } else {
         return false; /* also the end of the text */
      }
      result = (result << 4) | digit;
   }
   *value = result;
   return true;
}

bool
wii_title_from_path(const char *path, uint64_t *id)
{
   static const char k_title[] = "/title/";
   static const char k_content[] = "/content/";
   if (!path || !id) {
      return false;
   }
   for (const char *at = strstr(path, k_title); at; at = strstr(at + 1, k_title)) {
      const char *digits = at + sizeof(k_title) - 1u;
      uint32_t high;
      uint32_t low;
      if (read_hex32(digits, &high) && digits[8] == '/' && read_hex32(digits + 9, &low) &&
          strncmp(digits + 17, k_content, sizeof(k_content) - 1u) == 0) {
         *id = ((uint64_t) high << 32) | low;
         return true;
      }
   }
   return false;
}

void
wii_title_code(uint64_t id, char code[WII_TITLE_CODE])
{
   const uint32_t low = (uint32_t) id;
   for (unsigned i = 0; i < 4u; i++) {
      const char c = (char) (low >> (24u - 8u * i));
      if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) {
         snprintf(code, WII_TITLE_CODE, "%08x", (unsigned) low);
         return;
      }
      code[i] = c;
   }
   code[4] = '\0';
}

static bool
read_at(wii_nand *nand, const char *path, uint32_t offset, void *data, uint32_t size)
{
   int file;
   if (wii_nand_open(nand, path, WII_NAND_MODE_READ, &file) != WII_FS_OK) {
      return false;
   }
   const bool ok = wii_nand_seek(nand, file, (int32_t) offset, 0) == (int32_t) offset &&
                   wii_nand_read(nand, file, data, size) == (int32_t) size;
   wii_nand_close(nand, file);
   return ok;
}

/* Append one character as UTF-8, if it fits. */
static void
put_utf8(char *out, size_t size, size_t *used, uint32_t c)
{
   char bytes[3];
   size_t count;
   if (c < 0x80u) {
      bytes[0] = (char) c;
      count = 1;
   } else if (c < 0x800u) {
      bytes[0] = (char) (0xC0u | (c >> 6));
      bytes[1] = (char) (0x80u | (c & 0x3Fu));
      count = 2;
   } else {
      bytes[0] = (char) (0xE0u | (c >> 12));
      bytes[1] = (char) (0x80u | ((c >> 6) & 0x3Fu));
      bytes[2] = (char) (0x80u | (c & 0x3Fu));
      count = 3;
   }
   if (*used + count < size) {
      memcpy(out + *used, bytes, count);
      *used += count;
   }
}

/* A banner name: its two lines on one, or empty if there is none. */
static void
read_name(const uint8_t *text, char *name, size_t size)
{
   size_t used = 0;
   for (unsigned line = 0; line < 2u; line++) {
      bool space = used > 0;
      for (unsigned i = 0; i < IMET_LINE; i++) {
         const uint32_t c = load_be16(text + 2u * (line * IMET_LINE + i));
         if (c == 0) {
            break;
         }
         if (c <= 0x20u || c == 0x3000u) {
            space = used > 0;
            continue;
         }
         if (c >= 0xD800u && c < 0xE000u) {
            continue; /* no surrogate pairs in a name */
         }
         if (space) {
            put_utf8(name, size, &used, ' ');
            space = false;
         }
         put_utf8(name, size, &used, c);
      }
   }
   name[used] = '\0';
}

_Static_assert(WII_TITLE_BANNER_HEAD == IMET_AT + IMET_NAMES + IMET_LANGUAGE * IMET_NAME,
               "the head ends with the last name");

bool
wii_title_banner_name(const uint8_t *content, size_t size, char name[WII_TITLE_NAME])
{
   name[0] = '\0';
   if (size < WII_TITLE_BANNER_HEAD || memcmp(content + IMET_AT, "IMET", 4) != 0) {
      return false;
   }
   const uint8_t *names = content + IMET_AT + IMET_NAMES;
   read_name(names + IMET_ENGLISH * IMET_NAME, name, WII_TITLE_NAME);
   for (unsigned i = 0; i < IMET_LANGUAGE && name[0] == '\0'; i++) {
      read_name(names + i * IMET_NAME, name, WII_TITLE_NAME);
   }
   return name[0] != '\0';
}

typedef struct scan_state
{
   wii_nand *nand;
   wii_title *titles;
   unsigned max;
   unsigned count;
} scan_state;

/* The path of the content with @p index. */
static bool
content_path(wii_nand *nand, const char *folder, uint32_t index, char *path, size_t size)
{
   char tmd[WII_NAND_PATH_MAX];
   uint8_t record[TMD_CONTENT_SIZE];
   snprintf(tmd, sizeof(tmd), "%s/title.tmd", folder);
   /* Contents are normally in the order of their index, but need not be. */
   uint8_t count[2];
   if (!read_at(nand, tmd, TMD_COUNT, count, sizeof(count))) {
      return false;
   }
   for (uint32_t i = 0; i < load_be16(count); i++) {
      if (!read_at(nand, tmd, TMD_CONTENTS + i * TMD_CONTENT_SIZE, record, sizeof(record))) {
         return false;
      }
      if (load_be16(record + 4) == index) {
         snprintf(path, size, "%s/%08x.app", folder, (unsigned) load_be32(record));
         return (load_be16(record + 6) & TMD_SHARED) == 0;
      }
   }
   return false;
}

static bool
scan_entry(void *ctx, const char *name)
{
   scan_state *state = ctx;
   uint32_t low;
   if (state->count == state->max) {
      return false;
   }
   if (strlen(name) != 8u || !read_hex32(name, &low)) {
      return true;
   }
   wii_title *title = &state->titles[state->count];
   char folder[48];
   char path[WII_NAND_PATH_MAX];
   wii_nand_attr attr;
   uint8_t boot[2];
   memset(title, 0, sizeof(*title));
   title->id = ((uint64_t) DOWNLOADED_TITLES << 32) | low;
   snprintf(folder, sizeof(folder), "/title/%08x/%08x/content", DOWNLOADED_TITLES,
            (unsigned) low);

   snprintf(path, sizeof(path), "%s/title.tmd", folder);
   if (!read_at(state->nand, path, TMD_BOOT, boot, sizeof(boot)) ||
       !content_path(state->nand, folder, load_be16(boot), title->program,
                     sizeof(title->program))) {
      return true;
   }
   if (wii_nand_get_attr(state->nand, title->program, &attr) != WII_FS_OK) {
      return true;
   }
   wii_title_code(title->id, title->code);
   char banner[64];
   bool named = false;
   uint8_t head[WII_TITLE_BANNER_HEAD];
   if (content_path(state->nand, folder, 0, banner, sizeof(banner)) &&
       read_at(state->nand, banner, 0, head, sizeof(head))) {
      named = wii_title_banner_name(head, sizeof(head), title->name);
   }
   if (!named) {
      snprintf(title->name, sizeof(title->name), "%s", title->code);
   }
   state->count++;
   return true;
}

static int
compare_titles(const void *a, const void *b)
{
   const wii_title *left = a;
   const wii_title *right = b;
   const int by_name = strcasecmp(left->name, right->name);
   return by_name != 0 ? by_name : (left->id > right->id) - (left->id < right->id);
}

unsigned
wii_title_scan(wii_nand *nand, wii_title *titles, unsigned max)
{
   if (!nand || !titles || max == 0) {
      return 0;
   }
   char path[32];
   uint32_t count = 0;
   scan_state state = { nand, titles, max, 0 };
   snprintf(path, sizeof(path), "/title/%08x", DOWNLOADED_TITLES);
   if (wii_nand_list_dir(nand, path, UINT32_MAX, scan_entry, &state, &count) != WII_FS_OK) {
      return 0;
   }
   qsort(titles, state.count, sizeof(titles[0]), compare_titles);
   return state.count;
}

bool
wii_title_picture(wii_nand *nand, uint64_t id, uint8_t *rgba)
{
   char folder[48];
   char path[WII_NAND_PATH_MAX];
   size_t size = 0;
   snprintf(folder, sizeof(folder), "/title/%08x/%08x/content", (unsigned) (id >> 32),
            (unsigned) (uint32_t) id);
   if (!nand || !content_path(nand, folder, 0, path, sizeof(path))) {
      return false;
   }
   uint8_t *content = wii_nand_load(nand, path, &size);
   const bool drawn = content && wii_channel_icon_draw(content, size, rgba);
   free(content);
   return drawn;
}
