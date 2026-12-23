/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "icon_loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vm/png.h"

/* Core 0: the menu draws on core 1. */
#define LOADER_CORE OS_THREAD_ATTRIB_AFFINITY_CPU0

enum
{
   LOADER_IDLE = 0,  /* the menu may ask */
   LOADER_WORKING,   /* the thread owns path, pixels and loaded */
   LOADER_FINISHED,  /* the menu owns them */
};

static bool
load_icon(const char *path, uint8_t *pixels)
{
   FILE *file = fopen(path, "rb");
   if (!file) {
      return false;
   }
   bool loaded = false;
   /* One byte more than allowed, so that a larger file is noticed. */
   uint8_t *data = malloc(VM_PNG_MAX_FILE + 1u);
   if (data) {
      const size_t size = fread(data, 1, VM_PNG_MAX_FILE + 1u, file);
      loaded = vm_png_fit(data, size, MENU_ICON_WIDTH, MENU_ICON_HEIGHT, pixels);
      free(data);
   }
   fclose(file);
   return loaded;
}

static int
loader_main(int argc, void *argv)
{
   (void) argc;
   icon_loader *loader = argv;
   for (;;) {
      OSMessage message;
      OSReceiveMessage(&loader->requests, &message, OS_MESSAGE_FLAGS_BLOCKING);
      if (!message.message) {
         return 0;
      }
      loader->loaded = load_icon(loader->path, loader->pixels);
      __atomic_store_n(&loader->state, LOADER_FINISHED, __ATOMIC_RELEASE);
   }
}

bool
icon_loader_start(icon_loader *loader)
{
   memset(loader, 0, sizeof(*loader));
   OSInitMessageQueue(&loader->requests, &loader->request_message, 1);
   if (!OSCreateThread(&loader->thread, loader_main, 1, (char *) loader,
                       loader->stack + sizeof(loader->stack), sizeof(loader->stack),
                       OSGetThreadPriority(OSGetCurrentThread()) + 1,
                       (OSThreadAttributes) LOADER_CORE)) {
      return false;
   }
   OSSetThreadName(&loader->thread, "tucuxi icons");
   loader->started = true;
   OSResumeThread(&loader->thread);
   return true;
}

bool
icon_loader_request(icon_loader *loader, const char *path, uint32_t ticket)
{
   if (!loader->started || __atomic_load_n(&loader->state, __ATOMIC_ACQUIRE) != LOADER_IDLE) {
      return false;
   }
   loader->ticket = ticket;
   snprintf(loader->path, sizeof(loader->path), "%s", path);
   __atomic_store_n(&loader->state, LOADER_WORKING, __ATOMIC_RELEASE);
   OSMessage message = { .message = loader };
   OSSendMessage(&loader->requests, &message, OS_MESSAGE_FLAGS_BLOCKING);
   return true;
}

bool
icon_loader_take(icon_loader *loader, uint32_t *ticket, const uint8_t **pixels)
{
   if (__atomic_load_n(&loader->state, __ATOMIC_ACQUIRE) != LOADER_FINISHED) {
      return false;
   }
   *ticket = loader->ticket;
   *pixels = loader->loaded ? loader->pixels : NULL;
   return true;
}

void
icon_loader_done(icon_loader *loader)
{
   __atomic_store_n(&loader->state, LOADER_IDLE, __ATOMIC_RELEASE);
}

void
icon_loader_stop(icon_loader *loader)
{
   if (!loader->started) {
      return;
   }
   /* The thread takes each request before it works, so there is room. */
   OSMessage stop = { .message = NULL };
   OSSendMessage(&loader->requests, &stop, OS_MESSAGE_FLAGS_BLOCKING);
   int result = 0;
   OSJoinThread(&loader->thread, &result);
   loader->started = false;
}
