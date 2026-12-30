/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * disc_probe — can an Aroma app read a Wii disc in the console's own drive?
 *
 * In Wii U mode the system knows a Wii disc when it sees one (it offers to go
 * to Wii mode), but no program we know of reads one there. This one looks at
 * what the drive says, opens each of its devices raw, and checks what it reads.
 *
 * It writes nothing: FSA's raw write and format requests are not in this file.
 * /dev/odm is asked for the drive's state and, if a Wii disc cannot be read, to
 * spin it: the drive does not read before (WiiUBrew, "Disc drive").
 *
 * Requests: wut's filesystem_fsa.h (raw open, read, close), WiiUBrew
 * "/dev/odm" (states, motor). How the client is allowed to make them is described by
 * libmocha's source, https://github.com/wiiu-env/libmocha. No code is copied.
 */

#include <malloc.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <coreinit/filesystem_fsa.h>
#include <coreinit/ios.h>
#include <coreinit/mcp.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <vpad/input.h>
#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

#include "check.h"

#define ALIGNED __attribute__((aligned(0x40)))

#define MOCHA_UNLOCK_CLIENT 0x28u

#define ODM_DEVICE "/dev/odm"
#define ODM_AWAKE_MOTOR 0x02u
#define ODM_GET_DRIVE_STATE 0x04u
#define ODM_CONTROL_MOTOR 0x05u
#define ODM_MOTOR_START 1u
#define ODM_STATE_WII_DISC 5u

#define WAKE_SECONDS 20u

#define MAX_DEVICES 8u
#define PATH_SIZE 32u

#define CHUNK 0x40000u /* 256 KB, the most read at once */
#define SEQUENTIAL (32u << 20)
#define SEEKS 16u

static FILE *s_report;
static uint8_t *s_chunk;
static uint8_t *s_table;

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

/* ---- What the drive says ---- */

static const char *
state_name(uint32_t state)
{
   static const char *const names[] = { "none",          "starting",     "authentication",
                                        "getting ready", "a Wii U disc", "a Wii disc",
                                        "cleaning disc", "7",            "invalid disc",
                                        "dirty disc",    "no disc",      "invalid drive",
                                        "fatal",         "hard fatal",   "shut down" };
   return state < sizeof(names) / sizeof(names[0]) ? names[state] : "unknown";
}

/* Returns the state, or a negative error. */
static int32_t
probe_state(void)
{
   /* How long the answer is, is not documented: ask in more than one way. */
   static const struct
   {
      uint32_t in;
      uint32_t out;
   } sizes[] = { { 0, 4 }, { 0, 0x20 }, { 0x14, 0x20 } };
   static uint32_t buffer[0x10] ALIGNED;

   report("1. drive state");
   const IOSHandle odm = IOS_Open(ODM_DEVICE, IOS_OPEN_READ);
   if (odm < 0) {
      report("   %s: not opened (%d)", ODM_DEVICE, (int) odm);
      return odm;
   }
   int32_t state = -1;
   for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
      memset(buffer, 0, sizeof(buffer));
      const IOSError error = IOS_Ioctl(odm, ODM_GET_DRIVE_STATE, sizes[i].in ? buffer : NULL,
                                       sizes[i].in, buffer, sizes[i].out);
      report("   in %u out %u: %d, %u (%s)", (unsigned) sizes[i].in, (unsigned) sizes[i].out,
             (int) error, (unsigned) buffer[0], error < 0 ? "-" : state_name(buffer[0]));
      if (error >= 0) {
         state = (int32_t) buffer[0];
      }
   }
   IOS_Close(odm);
   return state;
}

/* ---- Its devices ---- */

static char s_devices[MAX_DEVICES][PATH_SIZE];
static unsigned s_device_count;

static void
add_device(const char *path)
{
   for (unsigned i = 0; i < s_device_count; i++) {
      if (strcmp(s_devices[i], path) == 0) {
         return;
      }
   }
   if (s_device_count < MAX_DEVICES && strlen(path) < PATH_SIZE) {
      strcpy(s_devices[s_device_count++], path);
   }
}

static void
list_devices(void)
{
   static MCPDevice list[32] ALIGNED;

   report("2. devices the system lists");
   s_device_count = 0;
   const int32_t mcp = MCP_Open();
   if (mcp < 0) {
      report("   no MCP (%d)", (int) mcp);
   } else {
      int count = 0;
      memset(list, 0, sizeof(list));
      const MCPError error = MCP_FullDeviceList(mcp, &count, list, sizeof(list));
      if (error < 0) {
         report("   no list (%d)", (int) error);
      }
      for (int i = 0; error >= 0 && i < count && i < 32; i++) {
         if (strncmp(list[i].type, "odd", 3) != 0) {
            continue;
         }
         char path[0x280];
         snprintf(path, sizeof(path), "%.*s", (int) sizeof(list[i].path), list[i].path);
         report("   %.8s index %u, %.8s, %s", list[i].type, (unsigned) list[i].index,
                list[i].filesystem, path);
         if (strncmp(path, "/dev/odd", 8) == 0) {
            add_device(path);
         }
      }
      MCP_Close(mcp);
   }
   /* Those the dumpers of Wii U discs use, listed or not. */
   add_device("/dev/odd01");
   add_device("/dev/odd02");
   add_device("/dev/odd03");
   add_device("/dev/odd04");
}

/* ---- Raw reads ---- */

typedef struct drive
{
   FSAClientHandle client;
   int32_t handle;
   uint32_t unit;    /* Bytes of a block, as asked for. */
   int32_t error;    /* Of the last failed read. */
} drive;

static int32_t
raw_open(FSAClientHandle client, const char *path, int32_t *handle)
{
   static FSARequest request ALIGNED;
   static FSAResponse response ALIGNED;
   memset(&request, 0, sizeof(request));
   memset(&response, 0, sizeof(response));
   strncpy(request.rawOpen.path, path, sizeof(request.rawOpen.path) - 1u);
   const IOSError error = IOS_Ioctl(client, FSA_COMMAND_RAW_OPEN, &request, sizeof(request),
                                    &response, sizeof(response));
   *handle = response.rawOpen.handle;
   return error;
}

static void
raw_close(FSAClientHandle client, int32_t handle)
{
   static FSARequest request ALIGNED;
   static FSAResponse response ALIGNED;
   memset(&request, 0, sizeof(request));
   request.rawClose.handle = handle;
   IOS_Ioctl(client, FSA_COMMAND_RAW_CLOSE, &request, sizeof(request), &response,
             sizeof(response));
}

/* `data` is aligned to 0x40. */
static bool
raw_read(drive *d, uint64_t block, uint32_t count, void *data)
{
   static FSARequest request ALIGNED;
   static FSAResponse response ALIGNED;
   static IOSVec vectors[3] ALIGNED;
   memset(&request, 0, sizeof(request));
   request.rawRead.blocks_offset = block;
   request.rawRead.count = count;
   request.rawRead.size = d->unit;
   request.rawRead.device_handle = (uint32_t) d->handle;
   memset(vectors, 0, sizeof(vectors));
   vectors[0].vaddr = &request;
   vectors[0].len = sizeof(request);
   vectors[1].vaddr = data;
   vectors[1].len = count * d->unit;
   vectors[2].vaddr = &response;
   vectors[2].len = sizeof(response);
   const IOSError error = IOS_Ioctlv(d->client, FSA_COMMAND_RAW_READ, 1, 2, vectors);
   if (error < 0) {
      d->error = error;
      return false;
   }
   return true;
}

/* For check_disc(): any offset and size. */
static bool
read_bytes(void *context, uint64_t offset, void *data, uint32_t size)
{
   drive *d = context;
   uint8_t *to = data;
   while (size > 0) {
      const uint32_t inner = (uint32_t) (offset % d->unit);
      const uint32_t now = size < d->unit - inner ? size : d->unit - inner;
      if (!raw_read(d, offset / d->unit, 1, s_chunk)) {
         report("   read at %08X%08X: error %d", (unsigned) (offset >> 32), (unsigned) offset,
                (int) d->error);
         return false;
      }
      memcpy(to, s_chunk + inner, now);
      to += now;
      offset += now;
      size -= now;
   }
   return true;
}

static void
measure(drive *d, const check_result *disc)
{
   const uint32_t count = CHUNK / d->unit;
   const uint64_t first = (disc->data + d->unit - 1u) / d->unit;
   const uint64_t blocks = disc->data_size / d->unit;
   if (blocks < SEQUENTIAL / d->unit) {
      return;
   }
   uint32_t done = 0;
   OSTime start = OSGetTime();
   while (done < SEQUENTIAL && WHBProcIsRunning()) {
      if (!raw_read(d, first + done / d->unit, count, s_chunk)) {
         report("   stopped after %u KB: error %d", (unsigned) (done >> 10), (int) d->error);
         return;
      }
      done += CHUNK;
   }
   uint32_t ms = (uint32_t) OSTicksToMilliseconds(OSGetTime() - start);
   report("   in order: %u KB in %u ms, %u KB/s", (unsigned) (done >> 10), (unsigned) ms,
          (unsigned) (ms ? (uint64_t) (done >> 10) * 1000u / ms : 0));

   uint32_t worst = 0;
   uint32_t total = 0;
   for (unsigned i = 0; i < SEEKS && WHBProcIsRunning(); i++) {
      /* Back and forth over the game: 7 has no factor in common with 16. */
      const uint64_t block = first + blocks / SEEKS * (i * 7u % SEEKS);
      start = OSGetTime();
      if (!raw_read(d, block, 1, s_chunk)) {
         report("   at %u of %u: error %d", i * 7u % SEEKS, SEEKS, (int) d->error);
         return;
      }
      ms = (uint32_t) OSTicksToMilliseconds(OSGetTime() - start);
      total += ms;
      worst = ms > worst ? ms : worst;
   }
   report("   jumping: %u ms a read, %u ms at worst", (unsigned) (total / SEEKS),
          (unsigned) worst);
}

/* Returns true once the disc was read and measured. */
static bool
probe_device(FSAClientHandle client, const char *path)
{
   static const uint32_t units[] = { 0x8000u, 0x800u };
   static FSADeviceInfo info ALIGNED;

   report("%s", path);
   const FSError known = FSAGetDeviceInfo(client, path, &info);
   if (known < 0) {
      report("   info: %s (%d)", FSAGetStatusStr(known), (int) known);
   } else {
      report("   info: %u sectors of %u", (unsigned) info.deviceSizeInSectors,
             (unsigned) info.deviceSectorSize);
   }
   drive d = { .client = client, .handle = -1 };
   const int32_t error = raw_open(client, path, &d.handle);
   if (error < 0) {
      report("   open: %s (%d)", FSAGetStatusStr((FSError) error), (int) error);
      return false;
   }
   report("   open: ok");
   bool good = false;
   for (unsigned i = 0; i < sizeof(units) / sizeof(units[0]) && !good; i++) {
      d.unit = units[i];
      if (!raw_read(&d, 0, 1, s_chunk)) {
         report("   blocks of %u: %s (%d)", (unsigned) d.unit, FSAGetStatusStr((FSError) d.error),
                (int) d.error);
         continue;
      }
      report("   blocks of %u: read", (unsigned) d.unit);
      const check_result disc = check_disc(read_bytes, &d, s_table, report);
      if (disc.table_matches) {
         good = true;
         measure(&d, &disc);
      }
   }
   raw_close(client, d.handle);
   return good;
}

/* Whether the first block can be read now; the error if not. */
static int32_t
try_read(FSAClientHandle client, const char *path)
{
   drive d = { .client = client, .handle = -1, .unit = 0x8000u };
   const int32_t error = raw_open(client, path, &d.handle);
   if (error < 0) {
      return error;
   }
   const bool read = raw_read(&d, 0, 1, s_chunk);
   raw_close(client, d.handle);
   return read ? 0 : d.error;
}

/* Send one motor request, then try to read for WAKE_SECONDS. Reports what
 * changes. */
static bool
wake_and_try(FSAClientHandle client, IOSHandle odm, uint32_t request, uint32_t command,
             const char *name)
{
   static uint32_t buffer[0x10] ALIGNED;
   static uint32_t answer[0x10] ALIGNED;

   memset(buffer, 0, sizeof(buffer));
   buffer[0] = command;
   /* The sizes the dumpers of Wii U discs use for /dev/odm. */
   const IOSError sent = IOS_Ioctl(odm, request, buffer, 0x14, buffer, 0x20);
   report("   %s: %d", name, (int) sent);

   uint32_t last_state = UINT32_MAX;
   int32_t last_error = 1;
   const OSTime start = OSGetTime();
   while (WHBProcIsRunning()) {
      const uint32_t ms = (uint32_t) OSTicksToMilliseconds(OSGetTime() - start);
      memset(answer, 0, sizeof(answer));
      const IOSError asked = IOS_Ioctl(odm, ODM_GET_DRIVE_STATE, NULL, 0, answer, 4);
      const uint32_t state = asked < 0 ? (uint32_t) asked : answer[0];
      const int32_t error = try_read(client, "/dev/odd01");
      if (state != last_state || error != last_error) {
         report("   %5u ms: %s, %s (%d)", (unsigned) ms, state_name(state),
                error < 0 ? FSAGetStatusStr((FSError) error) : "read", (int) error);
         last_state = state;
         last_error = error;
      }
      if (error >= 0) {
         return true;
      }
      if (ms >= WAKE_SECONDS * 1000u) {
         report("   no change after %u s", WAKE_SECONDS);
         return false;
      }
      OSSleepTicks(OSMillisecondsToTicks(250));
   }
   return false;
}

static bool
probe_awake(FSAClientHandle client)
{
   report("4. the same with the disc spinning");
   const IOSHandle odm = IOS_Open(ODM_DEVICE, IOS_OPEN_READ);
   if (odm < 0) {
      report("   %s: not opened (%d)", ODM_DEVICE, (int) odm);
      return false;
   }
   const bool awake =
      wake_and_try(client, odm, ODM_AWAKE_MOTOR, 0, "wake motor") ||
      wake_and_try(client, odm, ODM_CONTROL_MOTOR, ODM_MOTOR_START, "start motor");
   IOS_Close(odm);
   return awake && probe_device(client, "/dev/odd01");
}

static void
probe_drive(int32_t state)
{
   static uint8_t unlock[0x40] ALIGNED;

   report("3. raw reads");
   const FSAClientHandle client = FSAAddClient(NULL);
   if (client < 0) {
      report("   no file system client (%d)", (int) client);
      return;
   }
   const IOSError unlocked =
      IOS_Ioctl(client, MOCHA_UNLOCK_CLIENT, unlock, sizeof(unlock), unlock, sizeof(unlock));
   if (unlocked != IOS_ERROR_OK) {
      report("   Mocha did not allow it (%d): is this Aroma?", (int) unlocked);
      FSADelClient(client);
      return;
   }
   bool good = false;
   for (unsigned i = 0; i < s_device_count && !good && WHBProcIsRunning(); i++) {
      good = probe_device(client, s_devices[i]);
   }
   if (!good && state == (int32_t) ODM_STATE_WII_DISC && WHBProcIsRunning()) {
      good = probe_awake(client);
   }
   FSADelClient(client);
   report(good ? "RESULT: a Wii disc can be read in Wii U mode"
               : "RESULT: no Wii disc was read");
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
      snprintf(path, sizeof(path), "%s/disc_probe.txt", WHBGetSdCardMountPath());
      s_report = fopen(path, "w");
   }
   s_chunk = memalign(0x40, CHUNK);
   s_table = memalign(0x40, CHECK_BUFFER);
   FSAInit();

   report("disc_probe 2: writes nothing to the disc");
   bool again = s_chunk && s_table;
   while (WHBProcIsRunning()) {
      if (again) {
         again = false;
         const int32_t state = probe_state();
         list_devices();
         probe_drive(state);
         report("A: test again   HOME: leave");
      }
      again = s_chunk && s_table && pressed_a();
      WHBLogConsoleDraw();
      OSSleepTicks(OSMillisecondsToTicks(30));
   }
   if (s_report) {
      fclose(s_report);
   }
   free(s_table);
   free(s_chunk);
   WHBUnmountSdCard();
   WHBLogConsoleFree();
   WHBProcShutdown();
   return 0;
}
