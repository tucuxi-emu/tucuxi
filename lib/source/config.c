/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/config.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <whb/sdcard.h>

#include "vm/file.h"

/* Far more than a settings file needs; anything larger is something else. */
#define CONFIG_SIZE_MAX (64 * 1024)

/* Only called when there is no file. "x" refuses one that exists all the
 * same, so nothing the user wrote is ever replaced. */
static bool
write_new(const char *path, const char *text, size_t length)
{
   FILE *file = length > 0 ? fopen(path, "wx") : NULL;
   if (!file) {
      return false;
   }
   const bool written = fwrite(text, 1, length, file) == length;
   if (fclose(file) != 0 || !written) {
      remove(path); /* half a file; the next start tries again */
      return false;
   }
   return true;
}

static void
title_path(char *path, size_t size, const char *id, const char *suffix)
{
   snprintf(path, size, "%s%s/%s%s", WHBGetSdCardMountPath(), VM_CONFIG_TITLES_DIR, id, suffix);
}

/* Read a settings file, or write @p defaults, if any, when it is not there. *text is
 * NULL unless there is something to parse, and the caller's to free. */
static vm_config_status
load_file(const char *path, const char *defaults, size_t length, char **text, size_t *size)
{
   *text = NULL;
   *size = 0;
   struct stat info;
   if (stat(path, &info) != 0) {
      if (errno != ENOENT) {
         return VM_CONFIG_UNREADABLE;
      }
      if (!defaults) {
         return VM_CONFIG_NONE;
      }
      return write_new(path, defaults, length) ? VM_CONFIG_CREATED : VM_CONFIG_NOT_CREATED;
   }
   if (!S_ISREG(info.st_mode) || info.st_size > CONFIG_SIZE_MAX) {
      return VM_CONFIG_UNREADABLE;
   }
   if (info.st_size == 0) {
      return VM_CONFIG_LOADED; /* vm_read_file() refuses an empty file */
   }
   *text = (char *) vm_read_file(path, size);
   return *text ? VM_CONFIG_LOADED : VM_CONFIG_UNREADABLE;
}

vm_config_status
vm_config_load(wii_config *config, wii_config_warnings *warnings)
{
   wii_config_defaults(config);
   memset(warnings, 0, sizeof(*warnings));

   char path[256];
   snprintf(path, sizeof(path), "%s%s", WHBGetSdCardMountPath(), VM_CONFIG_FILE);
   char defaults[WII_CONFIG_FILE_MAX];
   const size_t length = wii_config_format(config, defaults, sizeof(defaults));
   char *text;
   size_t size;
   const vm_config_status status = load_file(path, defaults, length, &text, &size);
   if (text) {
      wii_config_parse(config, text, size, warnings);
      free(text);
   }
   return status;
}

vm_config_status
vm_config_load_title(wii_config *config, const char *id, wii_config_warnings *warnings)
{
   memset(warnings, 0, sizeof(*warnings));
   char path[512];
   title_path(path, sizeof(path), id, ".ini");
   char *text;
   size_t size;
   const vm_config_status status = load_file(path, NULL, 0, &text, &size);
   if (text) {
      wii_config_apply(config, text, size, warnings);
      free(text);
   }
   return status;
}

bool
vm_config_save_title(const wii_config *config, const wii_config *general, const char *id,
                     const char *name)
{
   char path[512];
   char fresh[512];
   title_path(path, sizeof(path), id, ".ini");
   title_path(fresh, sizeof(fresh), id, ".new");
   bool differs = false;
   for (unsigned key = 0; key < wii_config_keys(); key++) {
      differs = differs || !wii_config_equal(config, general, key);
   }
   if (!differs) {
      return remove(path) == 0 || errno == ENOENT;
   }
   char text[WII_CONFIG_FILE_MAX];
   const size_t length = wii_config_format_changes(config, general, name, text, sizeof(text));
   char dir[256];
   snprintf(dir, sizeof(dir), "%s%s", WHBGetSdCardMountPath(), VM_CONFIG_TITLES_DIR);
   mkdir(dir, 0777); /* fails if it is there, which is fine */
   remove(fresh); /* left by an earlier failure */
   if (!write_new(fresh, text, length)) {
      return false;
   }
   /* The card's file system does not rename over a file. */
   if (remove(path) != 0 && errno != ENOENT) {
      remove(fresh);
      return false;
   }
   return rename(fresh, path) == 0;
}

bool
vm_config_move_title(const char *from, const char *to)
{
   char old[512];
   char fresh[512];
   title_path(old, sizeof(old), from, ".ini");
   title_path(fresh, sizeof(fresh), to, ".ini");
   /* Fails if there is nothing to move, and if the new name is taken: the
    * card's file system does not rename over a file. */
   return rename(old, fresh) == 0;
}

vm_config_status
vm_config_load_rules(wii_sd_rules *rules, const char *app, wii_config_warnings *warnings)
{
   static const char *const dirs[] = { "/wiiu", "/wiiu/vm" };
   char path[256];
   for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
      snprintf(path, sizeof(path), "%s%s", WHBGetSdCardMountPath(), dirs[i]);
      mkdir(path, 0777); /* fails if it is there, which is fine */
   }
   wii_sd_rules_defaults(rules, app);
   memset(warnings, 0, sizeof(*warnings));

   snprintf(path, sizeof(path), "%s%s", WHBGetSdCardMountPath(), VM_PERMISSIONS_FILE);
   const char *defaults = wii_sd_rules_default_file();
   char *text;
   size_t size;
   const vm_config_status status = load_file(path, defaults, strlen(defaults), &text, &size);
   if (text) {
      wii_sd_rules_parse(rules, app, text, size, warnings);
      free(text);
   } else if (status == VM_CONFIG_CREATED) {
      wii_sd_rules_parse(rules, app, defaults, strlen(defaults), NULL);
   }
   return status;
}

const char *
vm_config_status_name(vm_config_status status)
{
   switch (status) {
   case VM_CONFIG_LOADED:
      return "loaded";
   case VM_CONFIG_CREATED:
      return "created";
   case VM_CONFIG_NOT_CREATED:
      return "missing-and-not-written";
   case VM_CONFIG_NONE:
      return "none";
   case VM_CONFIG_UNREADABLE:
   default:
      return "unreadable";
   }
}
