/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * usb_probe — can games be read from a USB drive, and how fast?
 *
 * Lists the partitions of each USB drive and measures it, and the SD card in
 * the same way to compare. It only reads: the library it uses
 * (vm/raw_device.h) has no function that writes.
 */

#include <malloc.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <coreinit/filesystem_fsa.h>
#include <coreinit/mcp.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <vpad/input.h>
#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

#include "vm/raw_device.h"
#include "wii/drive.h"

#define CHUNK 0x40000u /* 256 KB */
#define CLUSTER 0x8000u /* 32 KB, what a Wii disc is encrypted in */
#define IN_ORDER (32u << 20)
#define JUMPS 64u
#define JUMP_AREA (4ull << 30) /* a disc image is about this large */
#define MAX_PARTS 16u

static FILE *s_report;
static uint8_t *s_chunk;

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
since_us(OSTime start)
{
   return (uint32_t) OSTicksToMicroseconds(OSGetTime() - start);
}

static bool
read_sector(void *context, uint64_t sector, void *data)
{
   vm_raw_device *device = context;
   if (!vm_raw_device_read(device, sector, 1, s_chunk)) {
      return false;
   }
   memcpy(data, s_chunk, device->sector_size);
   return true;
}

static void
list_parts(vm_raw_device *device)
{
   wii_drive_part parts[MAX_PARTS];
   const int count =
      wii_drive_list(read_sector, device, device->sector_size, parts, MAX_PARTS);
   if (count < 0) {
      report("   first sector: not readable (%d)", (int) device->error);
   } else if (count == 0) {
      report("   no partitions: blank, or formatted by the Wii U");
   }
   for (int i = 0; i < count; i++) {
      const uint64_t sectors = parts[i].sectors ? parts[i].sectors : device->sectors;
      report("   partition %d: %s, %u MB", i + 1, wii_drive_format_name(parts[i].format),
             (unsigned) (sectors * device->sector_size >> 20));
   }
}

/* From different places each time, so that no cache has them. */
static void
measure_in_order(vm_raw_device *device, uint32_t size, uint64_t from)
{
   const uint32_t sectors = size / device->sector_size;
   uint64_t sector = from / device->sector_size;
   uint32_t done = 0;
   uint32_t worst = 0;
   const OSTime start = OSGetTime();
   while (done < IN_ORDER && WHBProcIsRunning()) {
      const OSTime one = OSGetTime();
      if (!vm_raw_device_read(device, sector, sectors, s_chunk)) {
         report("   error %d after %u KB", (int) device->error, (unsigned) (done >> 10));
         return;
      }
      const uint32_t us = since_us(one);
      worst = us > worst ? us : worst;
      sector += sectors;
      done += size;
   }
   const uint32_t us = since_us(start);
   report("   in order, %3u KB a read: %5u KB/s, worst %u us", (unsigned) (size >> 10),
          (unsigned) (us ? (uint64_t) (done >> 10) * 1000000u / us : 0), (unsigned) worst);
}

static void
measure_jumps(vm_raw_device *device, uint64_t area)
{
   const uint32_t sectors = CLUSTER / device->sector_size;
   const uint64_t step = area / JUMPS / device->sector_size;
   uint32_t total = 0;
   uint32_t worst = 0;
   for (unsigned i = 0; i < JUMPS && WHBProcIsRunning(); i++) {
      /* 27 has no factor in common with 64: each place once, far apart. */
      const uint64_t sector = step * (i * 27u % JUMPS);
      const OSTime start = OSGetTime();
      if (!vm_raw_device_read(device, sector, sectors, s_chunk)) {
         report("   jump %u: error %d", i, (int) device->error);
         return;
      }
      const uint32_t us = since_us(start);
      total += us;
      worst = us > worst ? us : worst;
   }
   report("   jumping, 32 KB a read: %u us, worst %u us", (unsigned) (total / JUMPS),
          (unsigned) worst);
}

static bool
probe(const char *path)
{
   vm_raw_device device;
   report("%s", path);
   if (!vm_raw_device_open(&device, path)) {
      report("   not opened: %s (%d)", FSAGetStatusStr((FSError) device.error),
             (int) device.error);
      return false;
   }
   const uint64_t size = device.sectors * device.sector_size;
   report("   %u MB, sectors of %u", (unsigned) (size >> 20), (unsigned) device.sector_size);
   if (device.sector_size >= 512u && device.sector_size <= WII_DRIVE_SECTOR_MAX) {
      list_parts(&device);
      if (size == 0 || size >= 8ull * IN_ORDER) {
         measure_in_order(&device, CLUSTER, 1ull * IN_ORDER);
         measure_in_order(&device, CHUNK, 3ull * IN_ORDER);
         measure_jumps(&device, size != 0 && size < JUMP_AREA ? size : JUMP_AREA);
      }
   }
   vm_raw_device_close(&device);
   return true;
}

static void
list_devices(void)
{
   static MCPDevice list[32] __attribute__((aligned(0x40)));
   const int32_t mcp = MCP_Open();
   if (mcp < 0) {
      return;
   }
   int count = 0;
   memset(list, 0, sizeof(list));
   if (MCP_FullDeviceList(mcp, &count, list, sizeof(list)) >= 0) {
      for (int i = 0; i < count && i < 32; i++) {
         if (strncmp(list[i].type, "usb", 3) == 0) {
            report("   listed: %.8s %u, %.8s", list[i].type, (unsigned) list[i].index,
                   list[i].filesystem);
         }
      }
   }
   MCP_Close(mcp);
}

static void
probe_all(void)
{
   report("1. USB");
   list_devices();
   const bool first = probe("/dev/usb01");
   const bool second = probe("/dev/usb02");
   report("2. SD card, to compare");
   probe("/dev/sdcard01");
   report(first || second ? "RESULT: a USB drive can be read" : "RESULT: no USB drive was read");
   report("A: test again   HOME: leave");
}

static bool
pressed_a(void)
{
   VPADStatus status;
   VPADReadError error;
   return VPADRead(VPAD_CHAN_0, &status, 1, &error) > 0 && error == VPAD_READ_SUCCESS &&
          (status.trigger & VPAD_BUTTON_A) != 0;
}

int
main(void)
{
   WHBProcInit();
   WHBLogConsoleInit();
   if (WHBMountSdCard()) {
      char path[320];
      snprintf(path, sizeof(path), "%s/usb_probe.txt", WHBGetSdCardMountPath());
      s_report = fopen(path, "w");
   }
   s_chunk = memalign(0x40, CHUNK);
   FSAInit();

   report("usb_probe: writes nothing to the drive");
   bool again = s_chunk != NULL;
   while (WHBProcIsRunning()) {
      if (again) {
         probe_all();
      }
      again = s_chunk && pressed_a();
      WHBLogConsoleDraw();
      OSSleepTicks(OSMillisecondsToTicks(30));
   }
   if (s_report) {
      fclose(s_report);
   }
   free(s_chunk);
   WHBUnmountSdCard();
   WHBLogConsoleFree();
   WHBProcShutdown();
   return 0;
}
