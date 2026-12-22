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
write_defaults(const char *path, const wii_config *defaults)
{
   char text[WII_CONFIG_FILE_MAX];
   const size_t length = wii_config_format(defaults, text, sizeof(text));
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

vm_config_status
vm_config_load(wii_config *config, wii_config_warnings *warnings)
{
   wii_config_defaults(config);
   memset(warnings, 0, sizeof(*warnings));

   char path[256];
   snprintf(path, sizeof(path), "%s%s", WHBGetSdCardMountPath(), VM_CONFIG_FILE);
   struct stat info;
   if (stat(path, &info) != 0) {
      if (errno != ENOENT) {
         return VM_CONFIG_UNREADABLE;
      }
      return write_defaults(path, config) ? VM_CONFIG_CREATED : VM_CONFIG_NOT_CREATED;
   }
   if (!S_ISREG(info.st_mode) || info.st_size > CONFIG_SIZE_MAX) {
      return VM_CONFIG_UNREADABLE;
   }
   if (info.st_size == 0) {
      return VM_CONFIG_LOADED; /* vm_read_file() refuses an empty file */
   }
   size_t size = 0;
   uint8_t *text = vm_read_file(path, &size);
   if (!text) {
      return VM_CONFIG_UNREADABLE;
   }
   wii_config_parse(config, (const char *) text, size, warnings);
   free(text);
   return VM_CONFIG_LOADED;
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
   case VM_CONFIG_UNREADABLE:
   default:
      return "unreadable";
   }
}
