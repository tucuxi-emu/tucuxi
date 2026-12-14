/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * recomp_probe — run one emitted block on the console and compare it with the
 * interpreter.
 *
 * This is the first executable check of the M2 emitter (ADR 0008 stage c). It
 * builds a guest block from hand-encoded PowerPC, discovers it with the
 * portable front end, emits it with `wii_recomp_emit_block`, places the words
 * in the Wii U codegen area, seals it and calls the result with a real
 * `wii_cpu`. The same program runs through the interpreter, and every GPR is
 * compared. The report goes to the SD card before the generated call as well
 * as after it, so a crash still leaves evidence.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

#include <coreinit/time.h>
#include <coreinit/thread.h>

#include "vm/codegen.h"
#include "wii/cpu.h"
#include "wii/memory.h"
#include "wii/recomp.h"
#include "wii/recomp_emit.h"

#define MEM_SIZE     0x00100000u
#define PROGRAM_ADDR 0x80003100u
#define EXIT_ADDR    0x80006000u

static char sMountPath[256];
static bool sSdReady = false;

static uint8_t *sMem1;
static uint8_t *sMem2;
static wii_memory sMemory;
static wii_cpu sInterp;
static wii_cpu sRecomp;
static vm_codegen sCodegen;

static uint32_t sAreaBase;
static uint32_t sAreaSize;
static uint32_t sEmittedWords;
static uint32_t sMismatches;
static uint32_t sFirstMismatchReg;
static uint32_t sFirstMismatchInterp;
static uint32_t sFirstMismatchRecomp;
static uint32_t sExpectedErrors;
static uint32_t sInterpHalt;
static uint32_t sRecompPc;
static uint32_t sStatus;

static const uint32_t sProgram[] = {
   0x38600029u, /* addi r3, r0, 41 */
   0x38630001u, /* addi r3, r3, 1 */
   0x3C801234u, /* lis r4, 0x1234 */
   0x60845678u, /* ori r4, r4, 0x5678 */
   0x1CA30003u, /* mulli r5, r3, 3 */
   0x5486463Eu, /* rlwinm r6, r4, 8, 24, 31 */
   0x7CE42A14u, /* add r7, r4, r5 */
   0x4E800020u, /* blr */
};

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
   snprintf(path, sizeof(path), "%s/recomp_probe.txt", sMountPath);
   FILE *file = fopen(path, "w");
   if (!file) {
      return;
   }
   fprintf(file, "recomp_probe: %s\n", stage);
   fprintf(file, "area: %08X+%08X\n", (unsigned) sAreaBase,
           (unsigned) sAreaSize);
   fprintf(file, "emitted: %u words\n", (unsigned) sEmittedWords);
   fprintf(file, "interp halt: %u\n", (unsigned) sInterpHalt);
   fprintf(file, "recomp pc: %08X\n", (unsigned) sRecompPc);
   fprintf(file, "mismatches: %u first: r%u interp=%08X recomp=%08X\n",
           (unsigned) sMismatches, (unsigned) sFirstMismatchReg,
           (unsigned) sFirstMismatchInterp, (unsigned) sFirstMismatchRecomp);
   fprintf(file, "expected errors: %u\n", (unsigned) sExpectedErrors);
   fprintf(file, "status: %u\n", (unsigned) sStatus);
   fclose(file);
}

static bool
setup_memory(void)
{
   sMem1 = memalign(64, MEM_SIZE);
   sMem2 = memalign(64, MEM_SIZE);
   if (!sMem1 || !sMem2) {
      return false;
   }
   if (!wii_memory_init(&sMemory, sMem1, MEM_SIZE, sMem2, MEM_SIZE)) {
      return false;
   }

   for (size_t i = 0; i < sizeof(sProgram) / sizeof(sProgram[0]); i++) {
      if (!wii_mem_write(&sMemory, PROGRAM_ADDR + (uint32_t) i * 4, 4,
                         sProgram[i])) {
         return false;
      }
   }
   return wii_mem_write(&sMemory, EXIT_ADDR, 4, 0x44000002u);
}

static bool
run_interpreter(void)
{
   wii_cpu_init(&sInterp, &sMemory, PROGRAM_ADDR);
   sInterp.lr = EXIT_ADDR;
   sInterpHalt = (uint32_t) wii_cpu_run(&sInterp, 1000);
   return sInterp.halt == WII_HALT_SC;
}

static bool
check_expected(const wii_cpu *cpu)
{
   bool ok = true;

   if (cpu->gpr[3] != 42u) {
      ok = false;
   }
   if (cpu->gpr[4] != 0x12345678u) {
      ok = false;
   }
   if (cpu->gpr[5] != 126u) {
      ok = false;
   }
   if (cpu->gpr[6] != 0x12u) {
      ok = false;
   }
   if (cpu->gpr[7] != 0x123456F6u) {
      ok = false;
   }
   return ok;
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

   if (!setup_memory()) {
      sStatus = 1;
      goto done;
   }

   wii_recomp_block block;
   if (!wii_recomp_discover(&sMemory, PROGRAM_ADDR, &block) ||
       block.end != WII_RECOMP_END_RETURN) {
      sStatus = 2;
      goto done;
   }

   uint32_t code[WII_RECOMP_MAX_CODE_WORDS];
   wii_recomp_emitter emitter;
   wii_recomp_emitter_init(&emitter, code, WII_ARRAY_SIZE(code));
   if (!wii_recomp_emit_block(&emitter, &block) || emitter.overflow) {
      sStatus = 3;
      goto done;
   }
   sEmittedWords = (uint32_t) emitter.count;

   if (!vm_codegen_init(&sCodegen, 256u * 1024u)) {
      sStatus = 4;
      goto done;
   }
   sAreaBase = (uint32_t) sCodegen.base;
   sAreaSize = sCodegen.size;

   void *destination = vm_codegen_alloc(&sCodegen, emitter.count * 4u, 64);
   if (!destination) {
      sStatus = 5;
      goto done;
   }
   memcpy(destination, code, emitter.count * 4u);
   if (!vm_codegen_seal(&sCodegen)) {
      sStatus = 6;
      goto done;
   }

   if (!run_interpreter()) {
      sStatus = 7;
      goto done;
   }

   wii_cpu_init(&sRecomp, &sMemory, PROGRAM_ADDR);
   sRecomp.lr = EXIT_ADDR;

   sStatus = 8;
   save_report("calling generated block");
   ((void (*)(wii_cpu *)) destination)(&sRecomp);

   sRecompPc = sRecomp.pc;
   for (unsigned i = 0; i < 32; i++) {
      if (sInterp.gpr[i] != sRecomp.gpr[i]) {
         if (sMismatches == 0) {
            sFirstMismatchReg = i;
            sFirstMismatchInterp = sInterp.gpr[i];
            sFirstMismatchRecomp = sRecomp.gpr[i];
         }
         sMismatches++;
      }
   }
   if (!check_expected(&sRecomp)) {
      sExpectedErrors++;
   }

   sStatus = (sMismatches == 0 && sExpectedErrors == 0 &&
              sRecompPc == EXIT_ADDR) ? 0u : 9u;

done:
   save_report("finished");
   print_line("recomp_probe");
   print_line("area=%08X+%08X words=%u", (unsigned) sAreaBase,
              (unsigned) sAreaSize, (unsigned) sEmittedWords);
   print_line("halt=%u pc=%08X mismatches=%u expected_errors=%u",
              (unsigned) sInterpHalt, (unsigned) sRecompPc,
              (unsigned) sMismatches, (unsigned) sExpectedErrors);
   print_line("status=%u", (unsigned) sStatus);

   if (sSdReady) {
      print_line("report: recomp_probe.txt");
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
   free(sMem1);
   free(sMem2);
   return 0;
}
