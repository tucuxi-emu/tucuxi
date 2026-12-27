/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/sd_rules.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define LINE_MAX_BYTES 256u

static char
lower(char c)
{
   return c >= 'A' && c <= 'Z' ? (char) (c - 'A' + 'a') : c;
}

static bool
same_name(const char *a, const char *b)
{
   while (*a && lower(*a) == lower(*b)) {
      a++;
      b++;
   }
   return lower(*a) == lower(*b);
}

/* True if @p path is @p folder or inside it. */
static bool
inside(const char *path, const char *folder)
{
   if (*folder == '\0') {
      return true;
   }
   while (*folder && lower(*path) == lower(*folder)) {
      path++;
      folder++;
   }
   return *folder == '\0' && (*path == '\0' || *path == '/');
}

static bool
set_rule(wii_sd_rules *rules, const char *path, wii_sd_access access)
{
   for (unsigned i = 0; i < rules->count; i++) {
      if (same_name(rules->rule[i].path, path)) {
         rules->rule[i].access = access;
         return true;
      }
   }
   if (rules->count == WII_SD_RULES_MAX || strlen(path) >= WII_SD_RULE_PATH) {
      return false;
   }
   wii_sd_rule *rule = &rules->rule[rules->count++];
   strcpy(rule->path, path);
   rule->access = access;
   return true;
}

void
wii_sd_rules_defaults(wii_sd_rules *rules, const char *app)
{
   char own[WII_SD_RULE_PATH];
   memset(rules, 0, sizeof(*rules));
   set_rule(rules, "", WII_SD_READ_WRITE);
   const int n = snprintf(own, sizeof(own), "apps/%s", app);
   if (n > 0 && (size_t) n < sizeof(own)) {
      set_rule(rules, "apps", WII_SD_NONE);
      set_rule(rules, own, WII_SD_READ_WRITE);
   }
}

wii_sd_access
wii_sd_rules_access(const wii_sd_rules *rules, const char *path)
{
   wii_sd_access access = WII_SD_READ_WRITE;
   size_t best = 0;
   for (unsigned i = 0; i < rules->count; i++) {
      const size_t length = strlen(rules->rule[i].path) + 1u;
      if (length > best && inside(path, rules->rule[i].path)) {
         best = length;
         access = rules->rule[i].access;
      }
   }
   return access;
}

bool
wii_sd_rules_shows_dir(const wii_sd_rules *rules, const char *path)
{
   if (wii_sd_rules_access(rules, path) & WII_SD_READ) {
      return true;
   }
   for (unsigned i = 0; i < rules->count; i++) {
      if (rules->rule[i].access != WII_SD_NONE && inside(rules->rule[i].path, path)) {
         return true;
      }
   }
   return false;
}

bool
wii_sd_rules_app(const char *path, char *app, size_t size)
{
   static const char prefix[] = "sd:/apps/";
   if (!path || strncmp(path, prefix, sizeof(prefix) - 1u) != 0) {
      return false;
   }
   path += sizeof(prefix) - 1u;
   const char *end = strchr(path, '/');
   if (!end || end == path || (size_t) (end - path) >= size) {
      return false;
   }
   memcpy(app, path, (size_t) (end - path));
   app[end - path] = '\0';
   return true;
}

/* ---- The file ----------------------------------------------------------- */

static void
warn(wii_config_warnings *warnings, unsigned line, const char *format, ...)
{
   if (!warnings) {
      return;
   }
   if (warnings->count < WII_CONFIG_WARNINGS_KEPT) {
      wii_config_warning *entry = &warnings->entry[warnings->count];
      va_list args;
      va_start(args, format);
      vsnprintf(entry->text, sizeof(entry->text), format, args);
      va_end(args);
      for (char *c = entry->text; *c; c++) {
         if (*c < 0x20 || *c > 0x7E) {
            *c = '?';
         }
      }
      entry->line = line;
   }
   warnings->count++;
}

static bool
read_access(const char *text, wii_sd_access *access)
{
   static const struct
   {
      const char *name;
      wii_sd_access access;
   } names[] = {
      { "None", WII_SD_NONE },
      { "ReadOnly", WII_SD_READ },
      { "WriteOnly", WII_SD_WRITE },
      { "ReadWrite", WII_SD_READ_WRITE },
   };
   for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
      if (same_name(text, names[i].name)) {
         *access = names[i].access;
         return true;
      }
   }
   return false;
}

static char *
trim(char *s)
{
   while (*s == ' ' || *s == '\t') {
      s++;
   }
   size_t n = strlen(s);
   while (n > 0 && (s[n - 1u] == ' ' || s[n - 1u] == '\t' || s[n - 1u] == '\r')) {
      s[--n] = '\0';
   }
   return s;
}

/* Cut a comment: '#' first on the line or after a space, outside quotes. */
static void
cut_comment(char *s)
{
   char quote = '\0';
   for (char *c = s; *c; c++) {
      if (quote) {
         quote = *c == quote ? '\0' : quote;
      } else if (*c == '"' || *c == '\'') {
         quote = *c;
      } else if (*c == '#' && (c == s || c[-1] == ' ' || c[-1] == '\t')) {
         *c = '\0';
         return;
      }
   }
}

/* Split `name: value`, with the name plain or in quotes. */
static bool
split(char *s, char **name, char **value)
{
   if (*s == '"' || *s == '\'') {
      char *end = strchr(s + 1, *s);
      if (!end) {
         return false;
      }
      *end = '\0';
      *name = s + 1;
      s = trim(end + 1);
      if (*s != ':') {
         return false;
      }
   } else {
      *name = s;
      s = strchr(s, ':');
      if (!s) {
         return false;
      }
   }
   *s = '\0';
   *name = trim(*name);
   *value = trim(s + 1);
   return **name != '\0';
}

/* One pass over the file: the entries called @p wanted go into @p rules.
 * Mistakes are only noted when @p warnings is set. */
static void
read_entries(wii_sd_rules *rules, const char *wanted, const char *text, size_t size,
             wii_config_warnings *warnings)
{
   bool ours = false;
   bool have_app = false;
   unsigned folder_indent = 0; /* 0: not known yet */
   unsigned sub_indent = 0;
   char folder[WII_SD_RULE_PATH] = ""; /* the open `Folder:`, or "" */
   unsigned number = 0;

   if (size >= 3 && memcmp(text, "\xEF\xBB\xBF", 3) == 0) {
      text += 3;
      size -= 3;
   }
   for (size_t at = 0; at < size;) {
      const char *end = memchr(text + at, '\n', size - at);
      const size_t length = end ? (size_t) (end - (text + at)) : size - at;
      char line[LINE_MAX_BYTES];
      number++;
      if (length >= sizeof(line) || memchr(text + at, '\0', length)) {
         warn(warnings, number, "line is too long or not text");
         at += length + 1u;
         continue;
      }
      memcpy(line, text + at, length);
      line[length] = '\0';
      at += length + 1u;

      cut_comment(line);
      unsigned indent = 0;
      while (line[indent] == ' ') {
         indent++;
      }
      const bool tab = line[indent] == '\t';
      char *body = trim(line);
      if (*body == '\0' || strcmp(body, "---") == 0) {
         continue;
      }
      if (tab) {
         warn(warnings, number, "indent with spaces, not tabs");
         continue;
      }
      char *name;
      char *value;
      if (!split(body, &name, &value)) {
         warn(warnings, number, "expected 'name:' or 'name: permission'");
         continue;
      }

      if (indent == 0) {
         ours = same_name(name, wanted);
         have_app = *value == '\0';
         folder_indent = 0;
         sub_indent = 0;
         folder[0] = '\0';
         if (!have_app) {
            warn(warnings, number, "'%.32s' needs folders below it, not a value", name);
            ours = false;
         }
         continue;
      }
      if (!have_app) {
         warn(warnings, number, "'%.32s' is not below a program", name);
         continue;
      }
      if (strpbrk(name, "/\\") || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
         warn(warnings, number, "'%.32s' is not one folder's name", name);
         folder[0] = '\0';
         continue;
      }
      if (folder_indent == 0) {
         folder_indent = indent;
      }
      const bool root = same_name(name, "Root");
      char path[WII_SD_RULE_PATH * 2u];
      if (indent == folder_indent) {
         folder[0] = '\0';
         sub_indent = 0;
         if (*value == '\0') {
            if (root || strlen(name) >= sizeof(folder)) {
               warn(warnings, number, "'%.32s' needs a permission", name);
            } else {
               strcpy(folder, name);
            }
            continue;
         }
         snprintf(path, sizeof(path), "%s", root ? "" : name);
      } else if (indent > folder_indent && folder[0] != '\0' &&
                 (sub_indent == 0 || indent == sub_indent)) {
         sub_indent = indent;
         if (*value == '\0') {
            warn(warnings, number, "'%.32s' needs a permission; folders go no deeper", name);
            continue;
         }
         snprintf(path, sizeof(path), "%s%s%s", folder, root ? "" : "/", root ? "" : name);
      } else {
         warn(warnings, number, "'%.32s' is indented wrongly or too deep", name);
         continue;
      }
      wii_sd_access access;
      if (!read_access(value, &access)) {
         warn(warnings, number, "'%.24s' is not None, ReadOnly, WriteOnly or ReadWrite", value);
      } else if (ours && !set_rule(rules, path, access)) {
         warn(warnings, number, "too many folders, or a name is too long");
      }
   }
}

void
wii_sd_rules_parse(wii_sd_rules *rules, const char *app, const char *text, size_t size,
                   wii_config_warnings *warnings)
{
   wii_sd_rules_defaults(rules, app);
   if (warnings) {
      memset(warnings, 0, sizeof(*warnings));
   }
   read_entries(rules, "Default", text, size, NULL);
   read_entries(rules, app, text, size, warnings);
}

const char *
wii_sd_rules_default_file(void)
{
   return "# What each program may do on the Wii's SD card (sd:/wiiu/vm/sd).\n"
          "# Indent with spaces. Delete this file to get it back as it was.\n"
          "#\n"
          "# program:                 its folder in apps, or Default for all of them\n"
          "#   folder: permission     a folder of the card\n"
          "#   folder:\n"
          "#     Root: permission     its loose files, and the folders not named here\n"
          "#     subfolder: permission\n"
          "#\n"
          "# Root right below the program is the card itself. Permissions:\n"
          "#   ReadWrite\n"
          "#   ReadOnly    changes are dropped when the program ends\n"
          "#   WriteOnly   new files are saved; those already there are hidden\n"
          "#   None        hidden, and never changed\n"
          "#\n"
          "# A program that is not listed sees its own folder in apps and everything\n"
          "# outside apps, and may change both. Other programs' folders are hidden.\n"
          "\n"
          "# These install or manage programs, so they need all of apps.\n"
          "libreshop:\n"
          "  apps: ReadWrite\n"
          "file_manager:\n"
          "  apps: ReadWrite\n"
          "wiixplorer:\n"
          "  apps: ReadWrite\n";
}
