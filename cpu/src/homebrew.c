/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/homebrew.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "nand_host.h"

/** Largest meta.xml read; real ones are a few KiB. */
#define META_MAX (64u * 1024u)
/** Longest host path built here. */
#define PATH_MAX_LENGTH 1024u

static bool
is_space(char c)
{
   return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* Find `needle` in [from, end); NULL if absent. */
static const char *
find(const char *from, const char *end, const char *needle)
{
   const size_t length = strlen(needle);
   for (const char *p = from; p + length <= end; p++) {
      if (memcmp(p, needle, length) == 0) {
         return p;
      }
   }
   return NULL;
}

/* Copy [from, to) into `out`, trimmed and with entities decoded. */
static void
copy_text(char *out, size_t size, const char *from, const char *to)
{
   static const struct
   {
      const char *entity;
      char c;
   } entities[] = { { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' },
                    { "&quot;", '"' }, { "&apos;", '\'' } };
   while (from < to && is_space(*from)) {
      from++;
   }
   while (to > from && is_space(to[-1])) {
      to--;
   }
   size_t used = 0;
   while (from < to && used + 1u < size) {
      char c = *from++;
      if (c == '&') {
         for (size_t i = 0; i < sizeof(entities) / sizeof(entities[0]); i++) {
            const size_t length = strlen(entities[i].entity);
            if ((size_t) (to - (from - 1)) >= length &&
                memcmp(from - 1, entities[i].entity, length) == 0) {
               c = entities[i].c;
               from += length - 1u;
               break;
            }
         }
      }
      out[used++] = c;
   }
   out[used] = '\0';
}

/* The text of the first <tag>...</tag> in [from, end), skipping over
 * elements that hold free text (a <name> inside <long_description> is not
 * the app's name). Returns false if there is none. */
static bool
element(const char *from, const char *end, const char *tag, char *out, size_t size,
        const char **after)
{
   char open[48];
   char close[48];
   snprintf(open, sizeof(open), "<%s>", tag);
   snprintf(close, sizeof(close), "</%s>", tag);
   const char *p = from;
   while (p < end) {
      const char *start = find(p, end, open);
      if (!start) {
         return false;
      }
      const char *skip = find(p, start, "<long_description>");
      if (skip) {
         const char *skip_end = find(skip, end, "</long_description>");
         if (!skip_end) {
            return false;
         }
         p = skip_end;
         continue;
      }
      const char *text = start + strlen(open);
      const char *stop = find(text, end, close);
      if (!stop) {
         return false;
      }
      copy_text(out, size, text, stop);
      if (after) {
         *after = stop + strlen(close);
      }
      return true;
   }
   return false;
}

bool
wii_homebrew_parse_meta(const char *xml, size_t size, wii_homebrew_meta *meta)
{
   if (!xml || !meta) {
      return false;
   }
   memset(meta, 0, sizeof(*meta));
   const char *end = xml + size;
   const char *app = find(xml, end, "<app");
   if (!app) {
      return false;
   }
   (void) element(app, end, "name", meta->name, sizeof(meta->name), NULL);
   if (!element(app, end, "coder", meta->coder, sizeof(meta->coder), NULL)) {
      (void) element(app, end, "author", meta->coder, sizeof(meta->coder), NULL);
   }
   (void) element(app, end, "version", meta->version, sizeof(meta->version), NULL);
   (void) element(app, end, "short_description", meta->short_description,
                  sizeof(meta->short_description), NULL);
   /* element() skips this one, so that tags quoted in it are not taken for
    * the app's own. */
   static const char long_open[] = "<long_description>";
   const char *text = find(app, end, long_open);
   const char *text_end = text ? find(text, end, "</long_description>") : NULL;
   if (text_end) {
      copy_text(meta->long_description, sizeof(meta->long_description),
                text + sizeof(long_open) - 1u, text_end);
   }

   const char *arguments = find(app, end, "<arguments>");
   const char *arguments_end = arguments ? find(arguments, end, "</arguments>") : NULL;
   if (arguments && arguments_end) {
      const char *p = arguments;
      while (meta->arg_count < WII_HOMEBREW_MAX_ARGS &&
             element(p, arguments_end, "arg", meta->args[meta->arg_count],
                     sizeof(meta->args[0]), &p)) {
         meta->arg_count++;
      }
   }
   return true;
}

/* Read <folder>/meta.xml into `meta`, if it is there. */
static void
read_meta(const char *folder, wii_homebrew_meta *meta)
{
   char path[PATH_MAX_LENGTH];
   const int length = snprintf(path, sizeof(path), "%s/meta.xml", folder);
   if (length < 0 || (size_t) length >= sizeof(path)) {
      return;
   }
   FILE *file = fopen(path, "rb");
   if (!file) {
      return;
   }
   char *xml = malloc(META_MAX);
   if (xml) {
      const size_t size = fread(xml, 1, META_MAX, file);
      wii_homebrew_meta parsed;
      if (wii_homebrew_parse_meta(xml, size, &parsed)) {
         *meta = parsed;
      }
      free(xml);
   }
   fclose(file);
}

typedef struct scan_state
{
   const char *apps_dir;
   wii_homebrew_app *apps;
   unsigned max;
   unsigned count;
} scan_state;

static bool
scan_entry(void *ctx, const char *name)
{
   scan_state *state = ctx;
   if (state->count == state->max || strlen(name) >= WII_HOMEBREW_TEXT) {
      return state->count < state->max;
   }
   char folder[PATH_MAX_LENGTH];
   const int length = snprintf(folder, sizeof(folder), "%s/%s", state->apps_dir, name);
   if (length < 0 || (size_t) length >= sizeof(folder) ||
       wii_nand_host_stat(folder, NULL) != WII_NAND_HOST_DIR) {
      return true;
   }
   static const char *const programs[] = { "boot.dol", "boot.elf" };
   for (size_t i = 0; i < sizeof(programs) / sizeof(programs[0]); i++) {
      char path[PATH_MAX_LENGTH];
      const int length = snprintf(path, sizeof(path), "%s/%s", folder, programs[i]);
      if (length < 0 || (size_t) length >= sizeof(path)) {
         break;
      }
      if (wii_nand_host_stat(path, NULL) == WII_NAND_HOST_FILE) {
         wii_homebrew_app *app = &state->apps[state->count++];
         memset(app, 0, sizeof(*app));
         snprintf(app->folder, sizeof(app->folder), "%s", name);
         snprintf(app->program, sizeof(app->program), "%s", programs[i]);
         read_meta(folder, &app->meta);
         if (app->meta.name[0] == '\0') {
            snprintf(app->meta.name, sizeof(app->meta.name), "%s", name);
         }
         break;
      }
   }
   return true;
}

static int
compare_apps(const void *a, const void *b)
{
   const wii_homebrew_app *left = a;
   const wii_homebrew_app *right = b;
   const int by_name = strcasecmp(left->meta.name, right->meta.name);
   return by_name != 0 ? by_name : strcmp(left->folder, right->folder);
}

unsigned
wii_homebrew_scan(const char *card_root, wii_homebrew_app *apps, unsigned max)
{
   if (!card_root || !apps || max == 0) {
      return 0;
   }
   char apps_dir[PATH_MAX_LENGTH];
   snprintf(apps_dir, sizeof(apps_dir), "%s/apps", card_root);
   scan_state state = { apps_dir, apps, max, 0 };
   if (!wii_nand_host_list(apps_dir, scan_entry, &state)) {
      return 0;
   }
   qsort(apps, state.count, sizeof(apps[0]), compare_apps);
   return state.count;
}

unsigned
wii_homebrew_argv(const wii_homebrew_app *app, char *path, size_t size, const char **args)
{
   snprintf(path, size, "sd:/apps/%s/%s", app->folder, app->program);
   args[0] = path;
   for (unsigned i = 0; i < app->meta.arg_count; i++) {
      args[1u + i] = app->meta.args[i];
   }
   return 1u + app->meta.arg_count;
}

/* Append "key=value\n"; false if it would not fit or value holds a line
 * break (the line format cannot carry one). */
static bool
launch_put(char *text, size_t size, size_t *used, const char *key, const char *value)
{
   if (strpbrk(value, "\r\n")) {
      return false;
   }
   const int n = snprintf(text + *used, size - *used, "%s=%s\n", key, value);
   if (n < 0 || (size_t) n >= size - *used) {
      return false;
   }
   *used += (size_t) n;
   return true;
}

size_t
wii_launch_format(const wii_launch_request *request, char *text, size_t size)
{
   if (!request || !text || size == 0) {
      return 0;
   }
   size_t used = 0;
   text[0] = '\0';
   bool ok = launch_put(text, size, &used, "program", request->program);
   for (unsigned i = 0; ok && i < request->arg_count && i < WII_LAUNCH_MAX_ARGS; i++) {
      ok = launch_put(text, size, &used, "arg", request->args[i]);
   }
   if (ok && request->return_to[0] != '\0') {
      ok = launch_put(text, size, &used, "return", request->return_to);
   }
   if (!ok) {
      text[0] = '\0';
      return 0;
   }
   return used;
}

static void
copy_value(char *out, size_t size, const char *value, size_t length)
{
   if (length >= size) {
      length = size - 1u;
   }
   memcpy(out, value, length);
   out[length] = '\0';
}

bool
wii_launch_parse(const char *text, size_t size, wii_launch_request *request)
{
   if (!text || !request) {
      return false;
   }
   memset(request, 0, sizeof(*request));
   size_t at = 0;
   while (at < size) {
      const char *line = text + at;
      const char *end = memchr(line, '\n', size - at);
      size_t length = end ? (size_t) (end - line) : size - at;
      at += length + (end ? 1u : 0u);
      if (length > 0 && line[length - 1u] == '\r') {
         length--;
      }
      if (length == 0 || line[0] == '#') {
         continue;
      }
      const char *equals = memchr(line, '=', length);
      if (!equals) {
         continue;
      }
      const size_t key = (size_t) (equals - line);
      const char *value = equals + 1;
      const size_t value_length = length - key - 1u;
      if (key == 7u && memcmp(line, "program", 7) == 0) {
         copy_value(request->program, sizeof(request->program), value, value_length);
      } else if (key == 3u && memcmp(line, "arg", 3) == 0) {
         if (request->arg_count < WII_LAUNCH_MAX_ARGS) {
            copy_value(request->args[request->arg_count], sizeof(request->args[0]), value,
                       value_length);
            request->arg_count++;
         }
      } else if (key == 6u && memcmp(line, "return", 6) == 0) {
         copy_value(request->return_to, sizeof(request->return_to), value, value_length);
      }
   }
   return request->program[0] != '\0';
}
