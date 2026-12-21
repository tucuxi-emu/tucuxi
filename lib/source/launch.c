/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/launch.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <coreinit/dynload.h>
#include <whb/sdcard.h>

#include "vm/file.h"

static void
launch_path(char *path, size_t size)
{
   snprintf(path, size, "%s%s", WHBGetSdCardMountPath(), VM_LAUNCH_FILE);
}

bool
vm_launch_write(const wii_launch_request *request)
{
   static char text[WII_LAUNCH_PATH * 2u + WII_LAUNCH_MAX_ARGS * (WII_HOMEBREW_TEXT + 8u)];
   const size_t length = wii_launch_format(request, text, sizeof(text));
   if (length == 0) {
      return false;
   }
   char path[256];
   launch_path(path, sizeof(path));
   FILE *file = fopen(path, "w");
   if (!file) {
      return false;
   }
   const bool written = fwrite(text, 1, length, file) == length;
   return fclose(file) == 0 && written;
}

bool
vm_launch_take(wii_launch_request *request)
{
   char path[256];
   launch_path(path, sizeof(path));
   size_t size = 0;
   uint8_t *text = vm_read_file(path, &size);
   if (!text) {
      return false;
   }
   remove(path);
   const bool parsed = wii_launch_parse((const char *) text, size, request);
   free(text);
   return parsed;
}

/* The RPX loader's status codes (librpxloader's RPXLoaderStatus); 0 is
 * success. Called through OSDynLoad, so the build needs no Aroma library. */
typedef int32_t (*rl_launch_homebrew_fn)(const char *bundle);

bool
vm_launch_bundle(const char *bundle, char *error, size_t error_size)
{
   OSDynLoad_Module module = NULL;
   if (OSDynLoad_Acquire("homebrew_rpx_loader", &module) != OS_DYNLOAD_OK) {
      if (error) {
         snprintf(error, error_size, "Aroma's RPX loader is not loaded");
      }
      return false;
   }
   rl_launch_homebrew_fn launch = NULL;
   if (OSDynLoad_FindExport(module, OS_DYNLOAD_EXPORT_FUNC, "RL_LaunchHomebrew",
                            (void **) &launch) != OS_DYNLOAD_OK ||
       !launch) {
      if (error) {
         snprintf(error, error_size, "RPX loader has no RL_LaunchHomebrew");
      }
      return false;
   }
   const int32_t status = launch(bundle);
   if (status != 0) {
      if (error) {
         snprintf(error, error_size, "RL_LaunchHomebrew(%s) failed (%d)", bundle, (int) status);
      }
      return false;
   }
   return true;
}
