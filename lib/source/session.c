/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/session.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include <coreinit/time.h>
#include <whb/log.h>
#include <whb/sdcard.h>

#include "vm/build.h"
#include "vm/file.h"
#include "wii/session.h"

/* The reports a run writes. */
static const char *const k_reports[] = { "vm_test", "vm_profile", "vm_shaders", "sd_changes" };

static wii_session s_session;
static char s_program[512];
static char s_commit[48];
static char s_folder[256]; /* "" without a session */
static OSTime s_start;

static void
root_path(const char *report, char *path, size_t size)
{
   snprintf(path, size, "%s/%s" VM_BUILD_SUFFIX ".txt", WHBGetSdCardMountPath(), report);
}

static bool
write_file(const char *path, const void *bytes, size_t size)
{
   FILE *file = fopen(path, "w");
   if (!file) {
      return false;
   }
   const bool written = fwrite(bytes, 1, size, file) == size;
   return fclose(file) == 0 && written;
}

static bool
write_record(void)
{
   char text[1024];
   char path[320];
   const size_t size = wii_session_format(&s_session, text, sizeof(text));
   snprintf(path, sizeof(path), "%s/session.txt", s_folder);
   return size != 0 && write_file(path, text, size);
}

void
vm_session_begin(const char *program, uint32_t size, uint32_t crc32, const char *commit)
{
   s_folder[0] = '\0';
#ifdef TUCUXI_DEV
   OSCalendarTime now;
   OSTicksToCalendarTime(OSGetTime(), &now);
   snprintf(s_program, sizeof(s_program), "%s", program);
   snprintf(s_commit, sizeof(s_commit), "%s", commit);
   s_session = (wii_session) {
      .build = VM_BUILD_TITLE,
      .commit = s_commit,
      .program = s_program,
      .size = size,
      .crc32 = crc32,
      .started = { (unsigned) now.tm_year, (unsigned) now.tm_mon + 1u, (unsigned) now.tm_mday,
                   (unsigned) now.tm_hour, (unsigned) now.tm_min, (unsigned) now.tm_sec },
   };
   s_start = OSGetSystemTime();
   wii_session_program_name(s_program, s_session.name);
   wii_session_make_id(&s_session, (uint32_t) s_start);

   /* An error shows when the record cannot be written. */
   snprintf(s_folder, sizeof(s_folder), "%s/wiiu/vm/sessions", WHBGetSdCardMountPath());
   (void) mkdir(s_folder, 0777);
   snprintf(s_folder, sizeof(s_folder), "%s/wiiu/vm/sessions/%s", WHBGetSdCardMountPath(),
            s_session.id);
   (void) mkdir(s_folder, 0777);
   if (write_record()) {
      WHBLogPrintf("session: %s", s_session.id);
   } else {
      WHBLogPrintf("session: cannot write to %s", s_folder);
      s_folder[0] = '\0';
   }
#else
   (void) program;
   (void) size;
   (void) crc32;
   (void) commit;
#endif
}

void
vm_session_path(const char *report, char *path, size_t size)
{
   if (s_folder[0]) {
      snprintf(path, size, "%s/%s.txt", s_folder, report);
   } else {
      root_path(report, path, size);
   }
}

void
vm_session_file(const char *file, char *path, size_t size)
{
   snprintf(path, size, "%s/%s", s_folder[0] ? s_folder : WHBGetSdCardMountPath(), file);
}

void
vm_session_end(const char *halt, const wii_sd_sync_stats *sync)
{
   if (!s_folder[0]) {
      return;
   }
   s_session.halt = halt;
   s_session.seconds = (uint32_t) OSTicksToSeconds(OSGetSystemTime() - s_start);
   s_session.sd_written = sync->files_written;
   s_session.sd_removed = sync->removed;
   s_session.sd_failures = sync->failures;
   if (!write_record()) {
      WHBLogPrint("session: cannot complete the record");
   }
   for (unsigned i = 0; i < sizeof(k_reports) / sizeof(k_reports[0]); i++) {
      char path[320];
      size_t size = 0;
      vm_session_path(k_reports[i], path, sizeof(path));
      uint8_t *bytes = vm_read_file(path, &size);
      if (bytes) {
         root_path(k_reports[i], path, sizeof(path));
         (void) write_file(path, bytes, size);
         free(bytes);
      }
   }
   s_folder[0] = '\0';
}
