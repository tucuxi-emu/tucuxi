/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wad_installer.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <coreinit/time.h>

#include "vm/console_keys.h"
#include "wii/channel_icon.h"
#include "wii/crypto.h"

/* Core 0: the menu draws on core 1. */
#define INSTALLER_CORE OS_THREAD_ATTRIB_AFFINITY_CPU0

enum
{
   INSTALLER_IDLE = 0, /* the menu may ask */
   INSTALLER_WORKING,  /* the thread owns the results */
   INSTALLER_FINISHED, /* the menu owns them */
};

_Static_assert(sizeof(((wad_installer *) 0)->pixels) == WII_CHANNEL_ICON_BYTES,
               "a channel's picture is as large as the menu shows it");

/* The thread's: too large for its stack, or aligned for IOS. */
static uint8_t s_otp[WII_OTP_SIZE] __attribute__((aligned(0x40)));
static wii_nand s_nand;

static bool
read_wad(void *context, uint32_t offset, void *data, uint32_t size)
{
   FILE *file = context;
   return fseek(file, (long) offset, SEEK_SET) == 0 && fread(data, 1, size, file) == size;
}

static wii_wad_result
open_wad(const wad_installer *installer, const wad_file *entry, FILE **file, wii_wad *wad)
{
   char path[sizeof(installer->folder) + sizeof(entry->file)];
   memset(wad, 0, sizeof(*wad));
   snprintf(path, sizeof(path), "%s/%s", installer->folder, entry->file);
   *file = fopen(path, "rb");
   if (!*file) {
      return WII_WAD_READ_ERROR;
   }
   long size = -1;
   if (fseek(*file, 0, SEEK_END) == 0) {
      size = ftell(*file);
   }
   return size < 0 ? WII_WAD_READ_ERROR
                   : wii_wad_open(wad, read_wad, *file, (uint32_t) size);
}

static void
close_wad(FILE *file, wii_wad *wad)
{
   wii_wad_close(wad);
   if (file) {
      fclose(file);
   }
}

/* ---- Listing ---------------------------------------------------------- */

static int
compare_files(const void *a, const void *b)
{
   const wad_file *left = a;
   const wad_file *right = b;
   const int by_name = strcasecmp(left->name, right->name);
   return by_name != 0 ? by_name : strcasecmp(left->file, right->file);
}

/* What a WAD holds, and its channel's name if there is a key for it. */
static void
inspect(const wad_installer *installer, wad_file *entry)
{
   FILE *file;
   wii_wad wad;
   uint8_t key[16];
   uint8_t head[WII_TITLE_BANNER_HEAD];
   char name[WII_TITLE_NAME];
   snprintf(entry->name, sizeof(entry->name), "%.*s", (int) strlen(entry->file) - 4, entry->file);
   entry->result = open_wad(installer, entry, &file, &wad);
   if (entry->result == WII_WAD_OK) {
      entry->title = wad.title;
      entry->version = wad.version;
      entry->bytes = wad.bytes;
      wii_title_code(wad.title, entry->code);
      entry->result =
         installer->keys ? wii_wad_find_key(&wad, s_otp, key) : WII_WAD_NO_KEY;
      if (entry->result == WII_WAD_OK &&
          wii_wad_read_head(&wad, key, head) == WII_WAD_OK &&
          wii_title_banner_name(head, sizeof(head), name)) {
         memcpy(entry->name, name, sizeof(name));
      }
      wii_wipe(key, sizeof(key));
   }
   close_wad(file, &wad);
}

static bool
open_nand(const wad_installer *installer)
{
   OSLockMutex(installer->nand_mutex);
   if (wii_nand_open_image(&s_nand, installer->nand_file, false, NULL)) {
      return true;
   }
   OSUnlockMutex(installer->nand_mutex);
   return false;
}

static void
close_nand(const wad_installer *installer)
{
   wii_nand_close_all(&s_nand);
   OSUnlockMutex(installer->nand_mutex);
}

static void
list_wads(wad_installer *installer)
{
   installer->count = 0;
   installer->more = false;
   DIR *folder = opendir(installer->folder);
   if (!folder) {
      return; /* none, like an empty one */
   }
   const struct dirent *found;
   while ((found = readdir(folder)) != NULL) {
      const size_t length = strlen(found->d_name);
      wad_file *entry = &installer->files[installer->count];
      /* macOS leaves "._" files on a card. */
      if (length <= 4u || length >= sizeof(entry->file) || found->d_name[0] == '.' ||
          strcasecmp(found->d_name + length - 4u, ".wad") != 0) {
         continue;
      }
      if (installer->count == WAD_INSTALLER_MAX) {
         installer->more = true;
         break;
      }
      memset(entry, 0, sizeof(*entry));
      memcpy(entry->file, found->d_name, length + 1u);
      installer->count++;
   }
   closedir(folder);

   installer->keys = installer->count > 0 && console_keys_read(s_otp, installer->dump);
   for (uint32_t i = 0; i < installer->count; i++) {
      if (__atomic_load_n(&installer->stop, __ATOMIC_RELAXED) != 0) {
         installer->count = i;
         break;
      }
      inspect(installer, &installer->files[i]);
   }
   wii_wipe(s_otp, sizeof(s_otp));
   /* Only now, and not for long: the menu waits for it to look again. */
   if (installer->count > 0 && open_nand(installer)) {
      for (uint32_t i = 0; i < installer->count; i++) {
         wad_file *entry = &installer->files[i];
         entry->installed = entry->title != 0 &&
                            wii_wad_installed_version(&s_nand, entry->title,
                                                      &entry->installed_version);
      }
      close_nand(installer);
   }
   qsort(installer->files, installer->count, sizeof(installer->files[0]), compare_files);
}

/* ---- One WAD ---------------------------------------------------------- */

/* Open the WAD and find its key; close_wad() in any case. */
static wii_wad_result
prepare(const wad_installer *installer, FILE **file, wii_wad *wad, uint8_t key[16])
{
   wii_wad_result result = open_wad(installer, &installer->files[installer->index], file, wad);
   if (result == WII_WAD_OK) {
      result = console_keys_read(s_otp, installer->dump) ? wii_wad_find_key(wad, s_otp, key)
                                                         : WII_WAD_NO_KEY;
      wii_wipe(s_otp, sizeof(s_otp));
   }
   return result;
}

static bool
load_picture(wad_installer *installer)
{
   FILE *file;
   wii_wad wad;
   uint8_t key[16];
   bool loaded = false;
   if (prepare(installer, &file, &wad, key) == WII_WAD_OK) {
      size_t size = 0;
      uint8_t *banner = wii_wad_read_banner(&wad, key, &size);
      loaded = banner && wii_channel_icon_draw(banner, size, installer->pixels);
      free(banner);
   }
   wii_wipe(key, sizeof(key));
   close_wad(file, &wad);
   return loaded;
}

static bool
progress(void *context, uint32_t done, uint32_t total)
{
   wad_installer *installer = context;
   if (total > 0) {
      const uint32_t percent = (uint32_t) ((uint64_t) done * 100u / total);
      __atomic_store_n(&installer->percent, percent, __ATOMIC_RELAXED);
   }
   return __atomic_load_n(&installer->stop, __ATOMIC_RELAXED) == 0;
}

static wii_wad_result
install(wad_installer *installer)
{
   FILE *file;
   wii_wad wad;
   uint8_t key[16];
   wii_wad_result result = prepare(installer, &file, &wad, key);
   if (result == WII_WAD_OK) {
      if (open_nand(installer)) {
         result = wii_wad_install(&wad, key, &s_nand, progress, installer);
         close_nand(installer);
      } else {
         result = WII_WAD_NAND_ERROR;
      }
   }
   wii_wipe(key, sizeof(key));
   close_wad(file, &wad);
   return result;
}

/* ---- The thread ------------------------------------------------------- */

static int
installer_main(int argc, void *argv)
{
   (void) argc;
   wad_installer *installer = argv;
   for (;;) {
      OSMessage message;
      OSReceiveMessage(&installer->requests, &message, OS_MESSAGE_FLAGS_BLOCKING);
      if (!message.message) {
         return 0;
      }
      const OSTime start = OSGetSystemTime();
      if (installer->job == WAD_JOB_LIST) {
         list_wads(installer);
      } else if (installer->job == WAD_JOB_PICTURE) {
         installer->loaded = load_picture(installer);
      } else {
         installer->result = install(installer);
      }
      installer->seconds = (uint32_t) OSTicksToSeconds(OSGetSystemTime() - start);
      __atomic_store_n(&installer->state, INSTALLER_FINISHED, __ATOMIC_RELEASE);
   }
}

bool
wad_installer_start(wad_installer *installer, const char *folder, const char *dump,
                    const char *nand_file, OSMutex *nand_mutex)
{
   if (installer->started) {
      return true;
   }
   memset(installer, 0, sizeof(*installer));
   snprintf(installer->folder, sizeof(installer->folder), "%s", folder);
   snprintf(installer->dump, sizeof(installer->dump), "%s", dump);
   snprintf(installer->nand_file, sizeof(installer->nand_file), "%s", nand_file);
   installer->nand_mutex = nand_mutex;
   OSInitMessageQueue(&installer->requests, &installer->request_message, 1);
   if (!OSCreateThread(&installer->thread, installer_main, 1, (char *) installer,
                       installer->stack + sizeof(installer->stack), sizeof(installer->stack),
                       OSGetThreadPriority(OSGetCurrentThread()) + 1,
                       (OSThreadAttributes) INSTALLER_CORE)) {
      return false;
   }
   OSSetThreadName(&installer->thread, "tucuxi wads");
   installer->started = true;
   OSResumeThread(&installer->thread);
   return true;
}

bool
wad_installer_idle(const wad_installer *installer)
{
   return __atomic_load_n(&installer->state, __ATOMIC_ACQUIRE) == INSTALLER_IDLE;
}

bool
wad_installer_begin(wad_installer *installer, wad_job job, uint32_t index, uint32_t ticket)
{
   if (!installer->started || !wad_installer_idle(installer) ||
       (job != WAD_JOB_LIST && index >= installer->count)) {
      return false;
   }
   installer->job = job;
   installer->index = index;
   installer->ticket = ticket;
   __atomic_store_n(&installer->percent, 0u, __ATOMIC_RELAXED);
   __atomic_store_n(&installer->stop, 0u, __ATOMIC_RELAXED);
   __atomic_store_n(&installer->state, INSTALLER_WORKING, __ATOMIC_RELEASE);
   OSMessage message = { .message = installer };
   OSSendMessage(&installer->requests, &message, OS_MESSAGE_FLAGS_BLOCKING);
   return true;
}

wad_job
wad_installer_finished(const wad_installer *installer)
{
   return __atomic_load_n(&installer->state, __ATOMIC_ACQUIRE) == INSTALLER_FINISHED
             ? installer->job
             : WAD_JOB_NONE;
}

void
wad_installer_done(wad_installer *installer)
{
   __atomic_store_n(&installer->state, INSTALLER_IDLE, __ATOMIC_RELEASE);
}

uint32_t
wad_installer_percent(const wad_installer *installer)
{
   return __atomic_load_n(&installer->percent, __ATOMIC_RELAXED);
}

void
wad_installer_cancel(wad_installer *installer)
{
   __atomic_store_n(&installer->stop, 1u, __ATOMIC_RELAXED);
}

void
wad_installer_stop(wad_installer *installer)
{
   if (!installer->started) {
      return;
   }
   wad_installer_cancel(installer);
   /* The thread takes each request before it works, so there is room. */
   OSMessage stop = { .message = NULL };
   OSSendMessage(&installer->requests, &stop, OS_MESSAGE_FLAGS_BLOCKING);
   int result = 0;
   OSJoinThread(&installer->thread, &result);
   installer->started = false;
}
