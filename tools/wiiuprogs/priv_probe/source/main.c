/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * priv_probe — the risky half of the CPU-side research.
 *
 * The safe probe (cpu_probe) answers "what memory can we map". This one answers
 * "can we get away without translating every access":
 *
 *   1. can an app install a program-exception callback and resume after a trap?
 *   2. is mfmsr allowed (i.e. are app threads supervisor or user mode)?
 *   3. is dcbi allowed?
 *   4. can a DSI callback catch a bad load and resume?
 *
 * It writes each step to the SD card before executing it, because a failure can
 * hang or crash the app. If it stops, the last line in priv_probe.txt says where.
 *
 * DO NOT run this before cpu_probe, and only on a console you can power-cycle.
 * It does not touch storage, IOS or the optical drive; the only side effects are
 * deliberate traps.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <coreinit/context.h>
#include <coreinit/exception.h>
#include <coreinit/memorymap.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

static char sMountPath[256];
static bool sSdReady = false;
static int sLineCount = 0;

static volatile uint32_t sTrapCount = 0;
static volatile uint32_t sLastSrr0 = 0;
static volatile uint32_t sLastDar = 0;
static volatile uint32_t sLastDsisr = 0;

static void
flushLine(const char *text)
{
   WHBLogPrint(text);

   if (sSdReady) {
      char path[320];
      snprintf(path, sizeof(path), "%s/priv_probe.txt", sMountPath);
      FILE *file = fopen(path, "a");
      if (file) {
         fprintf(file, "%s\n", text);
         fflush(file);
         fclose(file);
      }
   }

   sLineCount++;
}

static void
report(const char *fmt, ...)
{
   char line[128];
   va_list args;
   va_start(args, fmt);
   vsnprintf(line, sizeof(line), fmt, args);
   va_end(args);
   flushLine(line);
}

static BOOL
programHandler(OSContext *context)
{
   sTrapCount++;
   sLastSrr0 = context->srr0;
   context->srr0 += 4;
   return TRUE;
}

static BOOL
dsiHandler(OSContext *context)
{
   sTrapCount++;
   sLastSrr0 = context->srr0;
   sLastDar = context->dar;
   sLastDsisr = context->dsisr;
   context->srr0 += 4;
   return TRUE;
}

int
main(int argc, char **argv)
{
   WHBProcInit();
   WHBLogConsoleInit();

   if (WHBMountSdCard()) {
      snprintf(sMountPath, sizeof(sMountPath), "%s", WHBGetSdCardMountPath());
      sSdReady = true;
      char path[320];
      snprintf(path, sizeof(path), "%s/priv_probe.txt", sMountPath);
      FILE *file = fopen(path, "w");
      if (file) {
         fclose(file);
      }
   }

   report("priv_probe: privilege + exception probe");
   report("warning: a failure can hang this app");

   OSSetExceptionCallback(OS_EXCEPTION_TYPE_PROGRAM, programHandler);
   OSSetExceptionCallback(OS_EXCEPTION_TYPE_DSI, dsiHandler);
   report("handlers installed");
   report("query: 80000000=%X 90000000=%X A0000000=%X",
          (unsigned) OSQueryVirtAddr(0x80000000u),
          (unsigned) OSQueryVirtAddr(0x90000000u),
          (unsigned) OSQueryVirtAddr(0xA0000000u));

   uint32_t before = sTrapCount;
   report("test tw: start");
   asm volatile("tw 31,0,0" ::: "memory");
   report("tw: traps=%u srr0=%08X", sTrapCount - before, sLastSrr0);

   uint32_t msr = 0;
   before = sTrapCount;
   report("test mfmsr: start");
   asm volatile("mfmsr %0" : "=r"(msr));
   report("mfmsr: traps=%u msr=%08X", sTrapCount - before, msr);

   char buffer[64] __attribute__((aligned(32)));
   memset(buffer, 0, sizeof(buffer));
   before = sTrapCount;
   report("test dcbi: start");
   asm volatile("dcbi 0,%0" :: "r"(buffer) : "memory");
   report("dcbi: traps=%u", sTrapCount - before);

   uint32_t value = 0x80000000u;
   before = sTrapCount;
   report("control read 80000000: start");
   value = *(volatile uint32_t *) 0x80000000u;
   report("read 80000000: traps=%u val=%08X", sTrapCount - before, value);

   value = 0;
   before = sTrapCount;
   report("test dsi A0000000: start");
   value = *(volatile uint32_t *) 0xA0000000u;
   report("dsi: traps=%u dar=%08X dsisr=%08X val=%08X",
          sTrapCount - before, sLastDar, sLastDsisr, value);

   report("done; HOME to exit");

   while (WHBProcIsRunning()) {
      WHBLogConsoleDraw();
      OSSleepTicks(OSMillisecondsToTicks(50));
   }

   if (sSdReady) {
      WHBUnmountSdCard();
   }

   WHBLogConsoleFree();
   WHBProcShutdown();
   return 0;
}
