/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * vwii_probe — can an Aroma app install Wii channels without a PC?
 *
 * Two questions behind ADR 0020:
 *
 *   1. can we read the channels installed in the console's Wii mode, and are
 *      their contents stored decrypted?
 *   2. can we read the console's own Wii keys, so that a WAD needs no dump?
 *
 * It only reads. The Wii mode storage has no read-only mount, so the rule is
 * kept here: every file is opened with mode "r", and no FSA call that writes,
 * creates, renames, removes or changes a mode appears in this file. Keep it so:
 * a damaged Wii mode NAND is hard to repair.
 *
 * Keys are never shown, logged or saved. The report says only whether they are
 * there, and the buffer is wiped.
 *
 * The Mocha interface (device, request numbers, buffer sizes) is described by
 * libmocha's source, https://github.com/wiiu-env/libmocha. No code is copied.
 */

#include <malloc.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <coreinit/filesystem_fsa.h>
#include <coreinit/ios.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <mbedtls/sha1.h>
#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

#define MOCHA_DEVICE "/dev/iosuhax"
#define MOCHA_READ_OTP 0x08u
#define MOCHA_UNLOCK_CLIENT 0x28u
#define OTP_SIZE 0x400u

#define WII_DEVICE "/dev/slccmpt01"
#define WII_MOUNT "/vol/storage_slccmpt01"

/* TMD fields (WiiBrew, "Title metadata"). */
#define TMD_VERSION 0x1DCu
#define TMD_COUNT 0x1DEu
#define TMD_CONTENTS 0x1E4u
#define TMD_CONTENT_SIZE 0x24u
#define TMD_MAX 0x4A00u
#define TMD_SHARED 0x8000u

#define BLOCK 0x40000u

static FILE *s_report;
static uint8_t s_tmd[TMD_MAX] __attribute__((aligned(0x40)));
static uint8_t *s_block;

static void
report(const char *format, ...)
{
   char line[160];
   va_list args;
   va_start(args, format);
   vsnprintf(line, sizeof(line), format, args);
   va_end(args);
   WHBLogPrint(line);
   WHBLogConsoleDraw();
   if (s_report) {
      fprintf(s_report, "%s\n", line);
      fflush(s_report);
   }
}

static uint32_t
be16(const uint8_t *p)
{
   return (uint32_t) p[0] << 8 | p[1];
}

static uint32_t
be32(const uint8_t *p)
{
   return be16(p) << 16 | be16(p + 2);
}

/* ---- Keys ---- */

static bool
blank(const uint8_t *key)
{
   for (unsigned i = 1; i < 16u; i++) {
      if (key[i] != key[0]) {
         return false;
      }
   }
   return true; /* unprogrammed: all the same */
}

static void
wipe(uint8_t *data, size_t size)
{
   volatile uint8_t *p = data;
   while (size-- > 0) {
      *p++ = 0;
   }
}

static void
probe_keys(void)
{
   /* Places in the OTP (WiiUBrew, "Hardware/OTP"). A ticket names which of
    * the three its title uses. */
   static const struct
   {
      const char *name;
      uint32_t offset;
   } keys[] = { { "normal", 0x014u }, { "Korean", 0x348u }, { "Wii mode", 0x0D0u } };
   static uint8_t otp[OTP_SIZE] __attribute__((aligned(0x40)));

   report("1. keys");
   const IOSHandle mocha = IOS_Open(MOCHA_DEVICE, (IOSOpenMode) 0);
   if (mocha < 0) {
      report("   no Mocha (%d): is this Aroma?", (int) mocha);
      return;
   }
   const IOSError error = IOS_Ioctl(mocha, MOCHA_READ_OTP, NULL, 0, otp, sizeof(otp));
   IOS_Close(mocha);
   if (error < 0) {
      report("   not readable (%d)", (int) error);
   } else {
      for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
         report("   %s key: %s", keys[i].name, blank(otp + keys[i].offset) ? "blank" : "present");
      }
   }
   wipe(otp, sizeof(otp));
}

/* ---- Wii mode storage, reading only ---- */

static FSError
open_to_read(FSAClientHandle client, const char *path, FSAFileHandle *file)
{
   return FSAOpenFileEx(client, path, "r", (FSMode) 0, FS_OPEN_FLAG_NONE, 0, file);
}

/* Bytes read into `buffer` (aligned to 0x40), or a negative error. */
static int32_t
read_small(FSAClientHandle client, const char *path, void *buffer, uint32_t size)
{
   FSAFileHandle file;
   const FSError error = open_to_read(client, path, &file);
   if (error < 0) {
      return error;
   }
   const FSError count = FSAReadFile(client, buffer, 1, size, file, 0);
   FSACloseFile(client, file);
   return count;
}

/* Hash the first `size` bytes; false if they could not all be read. */
static bool
hash_file(FSAClientHandle client, const char *path, uint32_t size, uint8_t sha1[20])
{
   FSAFileHandle file;
   if (open_to_read(client, path, &file) < 0) {
      return false;
   }
   mbedtls_sha1_context hash;
   mbedtls_sha1_init(&hash);
   mbedtls_sha1_starts_ret(&hash);
   while (size > 0) {
      const uint32_t want = size < BLOCK ? size : BLOCK;
      const FSError count = FSAReadFile(client, s_block, 1, want, file, 0);
      if (count <= 0) {
         break;
      }
      mbedtls_sha1_update_ret(&hash, s_block, (size_t) count);
      size -= (uint32_t) count;
   }
   mbedtls_sha1_finish_ret(&hash, sha1);
   mbedtls_sha1_free(&hash);
   FSACloseFile(client, file);
   return size == 0;
}

typedef struct totals
{
   unsigned titles;
   unsigned good;
   uint64_t bytes;
   OSTime time;
} totals;

/* Compare a title's own contents with the hashes in its TMD: they match only
 * if the storage holds them decrypted. */
static void
probe_title(FSAClientHandle client, const char *group, const char *id, totals *sum)
{
   char path[128];
   snprintf(path, sizeof(path), WII_MOUNT "/title/%s/%s/content/title.tmd", group, id);
   const int32_t size = read_small(client, path, s_tmd, sizeof(s_tmd));
   if (size < (int32_t) TMD_CONTENTS) {
      report("   %s: no TMD (%d)", id, (int) size);
      return;
   }
   const uint32_t count = be16(s_tmd + TMD_COUNT);
   unsigned match = 0;
   unsigned wrong = 0;
   unsigned missing = 0;
   unsigned shared = 0;
   uint64_t bytes = 0;
   for (uint32_t i = 0; i < count; i++) {
      const uint8_t *entry = s_tmd + TMD_CONTENTS + i * TMD_CONTENT_SIZE;
      if (TMD_CONTENTS + (i + 1u) * TMD_CONTENT_SIZE > (uint32_t) size) {
         missing++;
         continue;
      }
      if ((be16(entry + 6) & TMD_SHARED) != 0) {
         shared++; /* in /shared1 */
         continue;
      }
      snprintf(path, sizeof(path), WII_MOUNT "/title/%s/%s/content/%08x.app", group, id,
               (unsigned) be32(entry));
      const uint32_t length = be32(entry + 12); /* the low half of eight bytes */
      uint8_t sha1[20];
      const OSTime start = OSGetTime();
      if (!hash_file(client, path, length, sha1)) {
         missing++;
         continue;
      }
      sum->time += OSGetTime() - start;
      bytes += length;
      if (memcmp(sha1, entry + 16, sizeof(sha1)) == 0) {
         match++;
      } else {
         wrong++;
      }
   }
   snprintf(path, sizeof(path), WII_MOUNT "/ticket/%s/%s.tik", group, id);
   FSAFileHandle ticket;
   const bool has_ticket = open_to_read(client, path, &ticket) >= 0;
   if (has_ticket) {
      FSACloseFile(client, ticket);
   }
   char code[5] = "    ";
   const uint32_t low = (uint32_t) strtoul(id, NULL, 16);
   for (unsigned i = 0; i < 4u; i++) {
      const char c = (char) (low >> (24u - 8u * i));
      code[i] = c > ' ' && c < 0x7F ? c : '.';
   }
   report("   %s v%u %uKB ok %u bad %u missing %u shared %u%s", code,
          (unsigned) be16(s_tmd + TMD_VERSION), (unsigned) (bytes >> 10), match, wrong, missing,
          shared, has_ticket ? "" : " NO TICKET");
   sum->titles++;
   sum->bytes += bytes;
   if (wrong == 0 && missing == 0 && has_ticket) {
      sum->good++;
   }
}

static void
probe_group(FSAClientHandle client, const char *group, const char *what, totals *sum)
{
   char path[64];
   snprintf(path, sizeof(path), WII_MOUNT "/title/%s", group);
   FSADirectoryHandle directory;
   const FSError error = FSAOpenDir(client, path, &directory);
   if (error < 0) {
      report("   %s: none (%d)", what, (int) error);
      return;
   }
   report("   %s:", what);
   static FSADirectoryEntry entry __attribute__((aligned(0x40)));
   while (WHBProcIsRunning() && FSAReadDir(client, directory, &entry) >= 0) {
      if ((entry.info.flags & FS_STAT_DIRECTORY) != 0 && strlen(entry.name) == 8u) {
         probe_title(client, group, entry.name, sum);
      }
   }
   FSACloseDir(client, directory);
}

static void
probe_storage(void)
{
   report("2. channels in Wii mode");
   const FSAClientHandle client = FSAAddClient(NULL);
   if (client < 0) {
      report("   no file system client (%d)", (int) client);
      return;
   }
   static uint8_t unlock[0x40] __attribute__((aligned(0x40)));
   const IOSError unlocked =
      IOS_Ioctl(client, MOCHA_UNLOCK_CLIENT, unlock, sizeof(unlock), unlock, sizeof(unlock));
   if (unlocked != IOS_ERROR_OK) {
      report("   Mocha did not allow it (%d)", (int) unlocked);
      FSADelClient(client);
      return;
   }
   /* A global mount, as libmocha makes: a local one is refused (permission).
    * Another program (FTP) may have it mounted: use that, and leave it. */
   const FSError mounted =
      FSAMount(client, WII_DEVICE, WII_MOUNT, FSA_MOUNT_FLAG_GLOBAL_MOUNT, NULL, 0);
   report("   mount: %s (%d)", mounted < 0 ? FSAGetStatusStr(mounted) : "ok", (int) mounted);
   if (mounted < 0 && mounted != FS_ERROR_ALREADY_EXISTS) {
      FSADelClient(client);
      return;
   }
   totals sum = { 0 };
   probe_group(client, "00010001", "downloaded channels", &sum);
   probe_group(client, "00010002", "system channels", &sum);
   const int32_t map = read_small(client, WII_MOUNT "/shared1/content.map", s_tmd, sizeof(s_tmd));
   report("   shared contents: %d", map < 0 ? (int) map : (int) (map / 28));
   const uint32_t ms = (uint32_t) OSTicksToMilliseconds(sum.time);
   report("   %u of %u titles whole, %u KB in %u ms", sum.good, sum.titles,
          (unsigned) (sum.bytes >> 10), (unsigned) ms);
   if (mounted >= 0) {
      /* It would outlive this program: do not leave it behind. */
      FSError left = FSAUnmount(client, WII_MOUNT, FSA_UNMOUNT_FLAG_NONE);
      if (left < 0) {
         left = FSAUnmount(client, WII_MOUNT, FSA_UNMOUNT_FLAG_FORCE);
      }
      report("   unmount: %d", (int) left);
   }
   FSADelClient(client);
}

int
main(void)
{
   WHBProcInit();
   WHBLogConsoleInit();
   if (WHBMountSdCard()) {
      char path[320];
      snprintf(path, sizeof(path), "%s/vwii_probe.txt", WHBGetSdCardMountPath());
      s_report = fopen(path, "w");
   }
   s_block = memalign(0x40, BLOCK);
   FSAInit();

   report("vwii_probe: reads only, shows no keys");
   probe_keys();
   if (s_block) {
      probe_storage();
   }
   report("done: press HOME to leave");
   if (s_report) {
      fclose(s_report);
      s_report = NULL;
   }
   while (WHBProcIsRunning()) {
      WHBLogConsoleDraw();
      OSSleepTicks(OSMillisecondsToTicks(50));
   }
   free(s_block);
   WHBUnmountSdCard();
   WHBLogConsoleFree();
   WHBProcShutdown();
   return 0;
}
