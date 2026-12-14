/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * codegen_probe — can an Aroma app generate and run PowerPC code?
 *
 * The M2 recompiler (ADR 0009) writes Espresso instructions at run time and
 * executes them from the codegen area. wut documents that area in
 * <coreinit/codegen.h>, but it also says codegen must be enabled in the app's
 * cos.xml and used from a specific core. This probe answers, on retail
 * hardware:
 *
 *   - is a codegen area present, and how large is it?
 *   - which core may use it, and is that the core we are on?
 *   - does OSCodegenCopy work, or does the RW/RX switch path work?
 *   - does generated code run and return the expected value?
 *
 * It copies two instructions (addi r3, r3, 1; blr) and calls the result with
 * 41, expecting 42. The report is written to the SD card before the call as
 * well as after it, so a crash still leaves evidence of how far it got. It
 * only uses documented coreinit APIs; it does not install exception handlers
 * or execute privileged instructions.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include <coreinit/cache.h>
#include <coreinit/codegen.h>
#include <coreinit/core.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

#define PROBE_STACK_SIZE 0x8000

static char sMountPath[256];
static bool sSdReady = false;

static volatile uint32_t sAreaAddress = 0;
static volatile uint32_t sAreaSize = 0;
static volatile uint32_t sAreaCopyOk = 0;
static volatile uint32_t sAreaDirectWrite = 0;
static volatile uint32_t sAreaModeOk = 0;
static volatile uint32_t sCallResult = 0;
static volatile uint32_t sCallMade = 0;
static volatile uint32_t sStatus = 0;
static volatile uint32_t sThreadCore = 0;
static volatile uint32_t sThreadResult = 0;
static volatile uint32_t sThreadCreated = 0;

static void
print_line(const char *fmt, ...)
{
   char line[160];
   va_list args;

   va_start(args, fmt);
   vsnprintf(line, sizeof(line), fmt, args);
   va_end(args);
   WHBLogPrint(line);
}

static void
save_report(const char *stage)
{
   if (!sSdReady) {
      return;
   }

   char path[320];
   snprintf(path, sizeof(path), "%s/codegen_probe.txt", sMountPath);
   FILE *file = fopen(path, "w");
   if (!file) {
      return;
   }

   fprintf(file, "codegen_probe: %s\n", stage);
   fprintf(file, "current core: %u\n", (unsigned) OSGetCoreId());
   fprintf(file, "codegen core: %u\n", (unsigned) OSGetCodegenCore());
   fprintf(file, "area: %08X+%08X\n", (unsigned) sAreaAddress,
           (unsigned) sAreaSize);
   fprintf(file, "codegen mode: %u sec mode: %u\n",
           (unsigned) OSGetCodegenMode(), (unsigned) OSGetSecCodeGenMode());
   fprintf(file, "thread: created=%u core=%u result=%u\n",
           (unsigned) sThreadCreated, (unsigned) sThreadCore,
           (unsigned) sThreadResult);
   fprintf(file, "copy: ok=%u direct=%u rx=%u\n", (unsigned) sAreaCopyOk,
           (unsigned) sAreaDirectWrite, (unsigned) sAreaModeOk);
   fprintf(file, "call: made=%u result=%u\n", (unsigned) sCallMade,
           (unsigned) sCallResult);
   fprintf(file, "status: %u\n", (unsigned) sStatus);
   fclose(file);
}

/*
 * 0x38630001 addi r3, r3, 1
 * 0x4E800020 blr
 * Entered as uint32_t (*)(uint32_t); the caller puts its argument in r3.
 */
static const uint32_t sAddOneCode[] = { 0x38630001u, 0x4E800020u };

static void
run_codegen_test(void)
{
   void *base = NULL;
   uint32_t size = 0;

   sThreadCore = OSGetCoreId();
   OSGetCodegenVirtAddrRange(&base, &size);
   sAreaAddress = (uint32_t) base;
   sAreaSize = size;

   if (!base || size < sizeof(sAddOneCode)) {
      sStatus = 1; /* no usable area */
      save_report("no area");
      return;
   }

   /* Path A: the documented copy API, which leaves the area executable. */
   if (OSCodegenCopy(base, (void *) sAddOneCode, sizeof(sAddOneCode))) {
      sAreaCopyOk = 1;
   } else {
      /* Path B: explicit writable mode, copy, then switch back to execute. */
      sAreaDirectWrite = 1;
      if (!OSSwitchSecCodeGenMode(CODEGEN_RW_)) {
         sStatus = 2; /* cannot enter RW mode */
         save_report("rw mode failed");
         return;
      }
      memcpy(base, sAddOneCode, sizeof(sAddOneCode));
      DCFlushRange(base, sizeof(sAddOneCode));
      if (!OSSwitchSecCodeGenMode(CODEGEN_R_X)) {
         sStatus = 3; /* cannot enter RX mode */
         save_report("rx mode failed");
         return;
      }
      sAreaModeOk = 1;
   }

   ICInvalidateRange(base, sizeof(sAddOneCode));

   sCallMade = 1;
   save_report("calling generated code");
   sCallResult = ((uint32_t (*)(uint32_t)) base)(41u);
   sStatus = (sCallResult == 42u) ? 0u : 4u;

   /* Leave the area writable for the next program that uses it. */
   OSSwitchSecCodeGenMode(CODEGEN_RW_);
   save_report("done");
}

static int
codegen_thread(int argc, void *argv)
{
   (void) argc;
   (void) argv;
   run_codegen_test();
   return 0;
}

static void
print_summary(void)
{
   print_line("codegen_probe");
   print_line("core=%u codegen core=%u", (unsigned) OSGetCoreId(),
              (unsigned) OSGetCodegenCore());
   print_line("area=%08X+%08X", (unsigned) sAreaAddress,
              (unsigned) sAreaSize);
   print_line("copy=%u direct=%u rx=%u", (unsigned) sAreaCopyOk,
              (unsigned) sAreaDirectWrite, (unsigned) sAreaModeOk);
   print_line("thread=%u core=%u result=%u", (unsigned) sThreadCreated,
              (unsigned) sThreadCore, (unsigned) sThreadResult);
   print_line("call=%u result=%u status=%u", (unsigned) sCallMade,
              (unsigned) sCallResult, (unsigned) sStatus);
}

int
main(int argc, char **argv)
{
   (void) argc;
   (void) argv;

   WHBProcInit();
   WHBLogConsoleInit();

   if (WHBMountSdCard()) {
      snprintf(sMountPath, sizeof(sMountPath), "%s", WHBGetSdCardMountPath());
      sSdReady = true;
   }

   save_report("start");

   const uint32_t codegen_core = OSGetCodegenCore();
   uint8_t *stack = NULL;
   OSThread thread;
   bool joined = false;

   if (codegen_core == OSGetCoreId()) {
      run_codegen_test();
   } else {
      stack = memalign(64, PROBE_STACK_SIZE);
      if (stack) {
         memset(&thread, 0, sizeof(thread));
         const uint32_t attributes = 1u << codegen_core;
         if (OSCreateThread(&thread, codegen_thread, 0, NULL,
                            stack + PROBE_STACK_SIZE, PROBE_STACK_SIZE,
                            16, attributes)) {
            sThreadCreated = 1;
            OSSetThreadAffinity(&thread, attributes);
            OSResumeThread(&thread);
            joined = OSJoinThread(&thread, (int *) &sThreadResult);
         }
      }
      if (!sThreadCreated || !joined) {
         /* Fall back to the current core and let the report show it. */
         sThreadCreated = 0;
         run_codegen_test();
      }
   }

   free(stack);
   save_report("finished");
   print_summary();

   if (sSdReady) {
      print_line("report: codegen_probe.txt");
      WHBUnmountSdCard();
   } else {
      print_line("sd: mount failed");
   }

   while (WHBProcIsRunning()) {
      WHBLogConsoleDraw();
      OSSleepTicks(OSMillisecondsToTicks(50));
   }

   WHBLogConsoleFree();
   WHBProcShutdown();
   return 0;
}
