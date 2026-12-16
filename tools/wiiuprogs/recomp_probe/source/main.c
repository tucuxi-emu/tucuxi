/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * recomp_probe — run emitted blocks on the console and compare them with the
 * interpreter.
 *
 * Stage (c)/(d) of ADR 0009. It builds two guest blocks from hand-encoded
 * PowerPC, discovers them with the portable front end, emits them with
 * `wii_recomp_emit_block`, places the words in the Wii U codegen area, seals
 * it and calls the results with real `wii_cpu` objects. The same programs run
 * through the interpreter, and every GPR (and the CR for the branch block) is
 * compared. The report goes to the SD card before the first generated call as
 * well as after it, so a crash still leaves evidence.
 *
 * Block A: integer ALU and `blr`.
 * Block B: `cmpwi` followed by a conditional branch, exercised both taken and
 * not taken.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include <coreinit/time.h>
#include <coreinit/thread.h>
#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

#include "vm/codegen.h"
#include "vm/recomp.h"
#include "wii/cpu.h"
#include "wii/memory.h"
#include "wii/recomp.h"
#include "wii/recomp_emit.h"
#include "wii/recomp_mem.h"

#define MEM_SIZE     0x00100000u
#define PROGRAM_ADDR 0x80003100u
#define EXIT_ADDR    0x80006000u
#define PROBE_UNUSED(value) ((void) (value))

static char sMountPath[256];
static bool sSdReady = false;

static uint8_t *sMem1;
static uint8_t *sMem2;
static wii_memory sMemory;
static vm_codegen sCodegen;

static uint32_t sAreaBase;
static uint32_t sAreaSize;
static uint32_t sWordsA;
static uint32_t sWordsB;
static uint32_t sWordsC;
static uint32_t sBlocksD;
static uint32_t sInstructionsD;
static uint32_t sMismatchesA;
static uint32_t sMismatchesB;
static uint32_t sMismatchesC;
static uint32_t sMismatchMaskC;
static uint32_t sMemoryMismatchesC;
static uint32_t sMismatchesD;
static uint32_t sMemoryMismatchesD;
static uint32_t sBlocksE;
static uint32_t sInstructionsE;
static uint32_t sMismatchesE;
static uint32_t sMemoryMismatchesE;
static uint32_t sInterpUsE;
static uint32_t sRecompUsE;
static uint32_t sInterpMipsE;
static uint32_t sRecompMipsE;
static uint32_t sExpectedErrors;
static uint32_t sPcA;
static uint32_t sPcB4;
static uint32_t sPcB5;
static uint32_t sPcC;
static uint32_t sPcD;
static uint32_t sPcE;
static uint32_t sHaltA;
static uint32_t sHaltB4;
static uint32_t sHaltB5;
static uint32_t sHaltC;
static uint32_t sHaltD;
static uint32_t sHaltE;
static uint32_t sStatus;

static const uint32_t sProgramA[] = {
   0x38600029u, /* addi r3, r0, 41 */
   0x38630001u, /* addi r3, r3, 1 */
   0x3C801234u, /* lis r4, 0x1234 */
   0x60845678u, /* ori r4, r4, 0x5678 */
   0x1CA30003u, /* mulli r5, r3, 3 */
   0x5486463Eu, /* rlwinm r6, r4, 8, 24, 31 */
   0x7CE42A14u, /* add r7, r4, r5 */
   0x4E800020u, /* blr */
};

static const uint32_t sProgramB[] = {
   0x2C030005u, /* cmpwi r3, 5 */
   0x40822EFCu, /* bne EXIT_ADDR */
   0x44000002u, /* sc (not-taken path) */
};

static const uint32_t sProgramC[] = {
   0x3C808000u, /* lis r4, 0x8000 */
   0x60841000u, /* ori r4, r4, 0x1000 */
   0x90640000u, /* stw r3, 0(r4) */
   0x80A40000u, /* lwz r5, 0(r4) */
   0x88C40001u, /* lbz r6, 1(r4) */
   0xA0E40002u, /* lhz r7, 2(r4) */
   0xB1040004u, /* sth r8, 4(r4) */
   0x4E800020u, /* blr */
};

static const uint32_t sProgramD[] = {
   0x38600000u, /* li r3, 0 */
   0x3880000Au, /* li r4, 10 */
   0x3CA08000u, /* lis r5, 0x8000 */
   0x60A51000u, /* ori r5, r5, 0x1000 */
   0x7C632214u, /* add r3, r3, r4 */
   0x3884FFFFu, /* addi r4, r4, -1 */
   0x2C040000u, /* cmpwi r4, 0 */
   0x4082FFF4u, /* bne 0x80003110 */
   0x90650000u, /* stw r3, 0(r5) */
   0x4E800020u, /* blr */
};

static const uint32_t sProgramE[] = {
   0x38600000u, /* li r3, 0 */
   0x3C80000Fu, /* lis r4, 0x000f */
   0x60844240u, /* ori r4, r4, 0x4240 (1,000,000) */
   0x3CA08000u, /* lis r5, 0x8000 */
   0x60A51000u, /* ori r5, r5, 0x1000 */
   0x38630001u, /* addi r3, r3, 1 */
   0x3884FFFFu, /* addi r4, r4, -1 */
   0x2C040000u, /* cmpwi r4, 0 */
   0x4082FFF4u, /* bne 0x80003114 */
   0x90650000u, /* stw r3, 0(r5) */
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
   fprintf(file, "A: words=%u halt=%u pc=%08X mismatches=%u\n",
           (unsigned) sWordsA, (unsigned) sHaltA, (unsigned) sPcA,
           (unsigned) sMismatchesA);
   fprintf(file, "B: words=%u halt=%u pc4=%08X pc5=%08X mismatches=%u\n",
           (unsigned) sWordsB, (unsigned) sHaltB4, (unsigned) sPcB4,
           (unsigned) sPcB5, (unsigned) sMismatchesB);
   fprintf(file, "C: words=%u halt=%u pc=%08X mismatches=%u mask=%08X memory=%u\n",
           (unsigned) sWordsC, (unsigned) sHaltC, (unsigned) sPcC,
           (unsigned) sMismatchesC, (unsigned) sMismatchMaskC,
           (unsigned) sMemoryMismatchesC);
   fprintf(file, "D: blocks=%u instructions=%u halt=%u pc=%08X mismatches=%u\n",
           (unsigned) sBlocksD, (unsigned) sInstructionsD, (unsigned) sHaltD,
           (unsigned) sPcD, (unsigned) sMismatchesD);
   fprintf(file, "E: blocks=%u instructions=%u interp_us=%u recomp_us=%u "
           "interp_millimips=%u recomp_millimips=%u mismatches=%u\n",
           (unsigned) sBlocksE, (unsigned) sInstructionsE,
           (unsigned) sInterpUsE, (unsigned) sRecompUsE,
           (unsigned) sInterpMipsE, (unsigned) sRecompMipsE,
           (unsigned) sMismatchesE);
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
   return wii_memory_init(&sMemory, sMem1, MEM_SIZE, sMem2, MEM_SIZE);
}

static bool
load_program(const uint32_t *program, size_t count)
{
   for (size_t i = 0; i < count; i++) {
      if (!wii_mem_write(&sMemory, PROGRAM_ADDR + (uint32_t) i * 4, 4,
                         program[i])) {
         return false;
      }
   }
   return wii_mem_write(&sMemory, EXIT_ADDR, 4, 0x44000002u);
}

static bool
emit_program(const uint32_t *program,
             size_t count,
             uint32_t *words,
             size_t *word_count,
             wii_recomp_block *block,
             const wii_recomp_ops *ops)
{
   wii_recomp_emitter emitter;

   if (!load_program(program, count) ||
       !wii_recomp_discover(&sMemory, PROGRAM_ADDR, block)) {
      return false;
   }
   wii_recomp_emitter_init(&emitter, words, WII_RECOMP_MAX_CODE_WORDS);
   if (!wii_recomp_emit_block(&emitter, block, ops) || emitter.overflow) {
      return false;
   }
   *word_count = emitter.count;
   return true;
}

static bool
run_interp(const uint32_t *program,
           size_t count,
           uint32_t argument,
           uint32_t r8_value,
           wii_cpu *cpu)
{
   if (!load_program(program, count)) {
      return false;
   }
   wii_cpu_init(cpu, &sMemory, PROGRAM_ADDR);
   cpu->gpr[3] = argument;
   cpu->gpr[8] = r8_value;
   cpu->lr = EXIT_ADDR;
   (void) wii_cpu_run(cpu, 10000000);
   return cpu->halt == WII_HALT_SC;
}

static unsigned
compare_gprs(const wii_cpu *expected, const wii_cpu *actual)
{
   unsigned mismatches = 0;

   for (unsigned i = 0; i < 32; i++) {
      if (expected->gpr[i] != actual->gpr[i]) {
         mismatches++;
      }
   }
   return mismatches;
}

static uint32_t
gpr_mismatch_mask(const wii_cpu *expected, const wii_cpu *actual)
{
   uint32_t mask = 0;

   for (unsigned i = 0; i < 32; i++) {
      if (expected->gpr[i] != actual->gpr[i]) {
         mask |= 1u << i;
      }
   }
   return mask;
}

static unsigned
compare_cr(const wii_cpu *expected, const wii_cpu *actual)
{
   return expected->cr == actual->cr ? 0u : 1u;
}

static bool
check_expected(const wii_cpu *cpu)
{
   return cpu->gpr[3] == 42u &&
          cpu->gpr[4] == 0x12345678u &&
          cpu->gpr[5] == 126u &&
          cpu->gpr[6] == 0x12u &&
          cpu->gpr[7] == 0x123456F6u;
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

   uint32_t code_a[WII_RECOMP_MAX_CODE_WORDS];
   uint32_t code_b[WII_RECOMP_MAX_CODE_WORDS];
   uint32_t code_c[WII_RECOMP_MAX_CODE_WORDS];
   size_t count_a = 0;
   size_t count_b = 0;
   size_t count_c = 0;
   wii_recomp_block block_a;
   wii_recomp_block block_b;
   wii_recomp_block block_c;
   wii_cpu interp_a;
   wii_cpu interp_b4;
   wii_cpu interp_b5;
   wii_cpu interp_c;
   wii_cpu interp_d;
   wii_cpu interp_e;
   uint32_t interp_memory_c[2] = { 0, 0 };
   uint32_t interp_memory_d = 0;
   uint32_t interp_memory_e = 0;
   const wii_recomp_ops ops = {
      (uint32_t) (uintptr_t) &wii_recomp_load,
      (uint32_t) (uintptr_t) &wii_recomp_store,
      0, /* native code only: these blocks check the emitter itself */
      0,
   };

   if (!emit_program(sProgramA, WII_ARRAY_SIZE(sProgramA), code_a, &count_a,
                     &block_a, &ops) ||
       block_a.end != WII_RECOMP_END_RETURN) {
      sStatus = 2;
      goto done;
   }
   sWordsA = (uint32_t) count_a;

   if (!run_interp(sProgramA, WII_ARRAY_SIZE(sProgramA), 0, 0, &interp_a)) {
      sHaltA = (uint32_t) interp_a.halt;
      sStatus = 3;
      goto done;
   }
   sHaltA = (uint32_t) interp_a.halt;

   if (!emit_program(sProgramB, WII_ARRAY_SIZE(sProgramB), code_b, &count_b,
                     &block_b, &ops) ||
       block_b.end != WII_RECOMP_END_CONDITIONAL) {
      sStatus = 4;
      goto done;
   }
   sWordsB = (uint32_t) count_b;

   if (!run_interp(sProgramB, WII_ARRAY_SIZE(sProgramB), 4, 0, &interp_b4) ||
       !run_interp(sProgramB, WII_ARRAY_SIZE(sProgramB), 5, 0, &interp_b5)) {
      sHaltB4 = (uint32_t) interp_b4.halt;
      sHaltB5 = (uint32_t) interp_b5.halt;
      sStatus = 5;
      goto done;
   }
   sHaltB4 = (uint32_t) interp_b4.halt;
   sHaltB5 = (uint32_t) interp_b5.halt;

   if (!emit_program(sProgramC, WII_ARRAY_SIZE(sProgramC), code_c, &count_c,
                     &block_c, &ops) ||
       block_c.end != WII_RECOMP_END_RETURN) {
      sStatus = 6;
      goto done;
   }
   sWordsC = (uint32_t) count_c;

   PROBE_UNUSED(wii_mem_write(&sMemory, 0x80001000u, 4, 0));
   PROBE_UNUSED(wii_mem_write(&sMemory, 0x80001004u, 4, 0));
   if (!run_interp(sProgramC, WII_ARRAY_SIZE(sProgramC), 0x11223344u, 0xABCDu,
                   &interp_c)) {
      sHaltC = (uint32_t) interp_c.halt;
      sStatus = 7;
      goto done;
   }
   sHaltC = (uint32_t) interp_c.halt;
   PROBE_UNUSED(wii_mem_read(&sMemory, 0x80001000u, 4, &interp_memory_c[0]));
   PROBE_UNUSED(wii_mem_read(&sMemory, 0x80001004u, 4, &interp_memory_c[1]));

   PROBE_UNUSED(wii_mem_write(&sMemory, 0x80001000u, 4, 0));
   if (!run_interp(sProgramD, WII_ARRAY_SIZE(sProgramD), 0, 0, &interp_d)) {
      sHaltD = (uint32_t) interp_d.halt;
      sStatus = 13;
      goto done;
   }
   sHaltD = (uint32_t) interp_d.halt;
   PROBE_UNUSED(wii_mem_read(&sMemory, 0x80001000u, 4, &interp_memory_d));

   PROBE_UNUSED(wii_mem_write(&sMemory, 0x80001000u, 4, 0));
   const OSTime interp_start = OSGetSystemTime();
   if (!run_interp(sProgramE, WII_ARRAY_SIZE(sProgramE), 0, 0, &interp_e)) {
      sHaltE = (uint32_t) interp_e.halt;
      sStatus = 15;
      goto done;
   }
   sInterpUsE = (uint32_t) OSTicksToMicroseconds(OSGetSystemTime() -
                                                 interp_start);
   sHaltE = (uint32_t) interp_e.halt;
   if (sInterpUsE != 0) {
      sInterpMipsE = (uint32_t) (interp_e.instructions * 1000u /
                                 sInterpUsE);
   }
   PROBE_UNUSED(wii_mem_read(&sMemory, 0x80001000u, 4, &interp_memory_e));

   if (!vm_codegen_init(&sCodegen, 256u * 1024u)) {
      sStatus = 8;
      goto done;
   }
   sAreaBase = (uint32_t) sCodegen.base;
   sAreaSize = sCodegen.size;

   void *dest_a = vm_codegen_alloc(&sCodegen, count_a * 4u, 64);
   void *dest_b = vm_codegen_alloc(&sCodegen, count_b * 4u, 64);
   void *dest_c = vm_codegen_alloc(&sCodegen, count_c * 4u, 64);
   if (!dest_a || !dest_b || !dest_c) {
      sStatus = 9;
      goto done;
   }
   memcpy(dest_a, code_a, count_a * 4u);
   memcpy(dest_b, code_b, count_b * 4u);
   memcpy(dest_c, code_c, count_c * 4u);
   if (!vm_codegen_seal(&sCodegen)) {
      sStatus = 10;
      goto done;
   }

   wii_cpu recomp_a;
   wii_cpu_init(&recomp_a, &sMemory, PROGRAM_ADDR);
   recomp_a.lr = EXIT_ADDR;
   sStatus = 11;
   save_report("calling block A");
   ((void (*)(wii_cpu *)) dest_a)(&recomp_a);
   sPcA = recomp_a.pc;
   sMismatchesA = compare_gprs(&interp_a, &recomp_a);
   if (!check_expected(&recomp_a)) {
      sExpectedErrors++;
   }
   if (sPcA != EXIT_ADDR) {
      sExpectedErrors++;
   }

   sMismatchesB = 0;
   for (unsigned case_index = 0; case_index < 2; case_index++) {
      const uint32_t value = case_index == 0 ? 4u : 5u;
      const wii_cpu *expected = case_index == 0 ? &interp_b4 : &interp_b5;
      wii_cpu recomp_b;

      wii_cpu_init(&recomp_b, &sMemory, PROGRAM_ADDR);
      recomp_b.gpr[3] = value;
      save_report(case_index == 0 ? "calling block B (taken)"
                                  : "calling block B (fallthrough)");
      ((void (*)(wii_cpu *)) dest_b)(&recomp_b);

      if (case_index == 0) {
         sPcB4 = recomp_b.pc;
      } else {
         sPcB5 = recomp_b.pc;
      }
      sMismatchesB += compare_gprs(expected, &recomp_b);
      sMismatchesB += compare_cr(expected, &recomp_b);

      const uint32_t expected_pc = value == 4u ? EXIT_ADDR : PROGRAM_ADDR + 8u;
      if (recomp_b.pc != expected_pc) {
         sExpectedErrors++;
      }
   }

   PROBE_UNUSED(wii_mem_write(&sMemory, 0x80001000u, 4, 0));
   PROBE_UNUSED(wii_mem_write(&sMemory, 0x80001004u, 4, 0));
   wii_cpu recomp_c;
   wii_cpu_init(&recomp_c, &sMemory, PROGRAM_ADDR);
   recomp_c.gpr[3] = 0x11223344u;
   recomp_c.gpr[8] = 0xABCDu;
   recomp_c.lr = EXIT_ADDR;
   save_report("calling block C");
   ((void (*)(wii_cpu *)) dest_c)(&recomp_c);

   sPcC = recomp_c.pc;
   sMismatchesC = compare_gprs(&interp_c, &recomp_c);
   sMismatchMaskC = gpr_mismatch_mask(&interp_c, &recomp_c);
   uint32_t memory_c[2] = { 0, 0 };
   PROBE_UNUSED(wii_mem_read(&sMemory, 0x80001000u, 4, &memory_c[0]));
   PROBE_UNUSED(wii_mem_read(&sMemory, 0x80001004u, 4, &memory_c[1]));
   if (memory_c[0] != interp_memory_c[0]) {
      sMemoryMismatchesC++;
   }
   if (memory_c[1] != interp_memory_c[1]) {
      sMemoryMismatchesC++;
   }
   if (recomp_c.gpr[5] != 0x11223344u ||
       recomp_c.gpr[6] != 0x22u ||
       recomp_c.gpr[7] != 0x3344u ||
       memory_c[0] != 0x11223344u ||
       memory_c[1] != 0xABCD0000u ||
       sPcC != EXIT_ADDR) {
      sExpectedErrors++;
   }

   if (!load_program(sProgramD, WII_ARRAY_SIZE(sProgramD))) {
      sStatus = 17;
      goto done;
   }
   PROBE_UNUSED(wii_mem_write(&sMemory, 0x80001000u, 4, 0));
   wii_cpu recomp_d;
   /* Static: a vm_recomp is about 90 KB, too large for main's stack. */
   static vm_recomp dispatcher;
   wii_cpu_init(&recomp_d, &sMemory, PROGRAM_ADDR);
   recomp_d.lr = EXIT_ADDR;
   if (!vm_recomp_init(&dispatcher, &recomp_d, &sCodegen)) {
      sStatus = 14;
      goto done;
   }
   save_report("running block D");
   for (unsigned i = 0; i < 200 && recomp_d.halt == WII_HALT_NONE &&
                        recomp_d.pc != EXIT_ADDR; i++) {
      if (!vm_recomp_step(&dispatcher)) {
         break;
      }
   }
   sBlocksD = dispatcher.count;
   sInstructionsD = (uint32_t) dispatcher.instructions;
   sPcD = recomp_d.pc;
   sMismatchesD = compare_gprs(&interp_d, &recomp_d);
   uint32_t memory_d = 0;
   PROBE_UNUSED(wii_mem_read(&sMemory, 0x80001000u, 4, &memory_d));
   if (memory_d != interp_memory_d) {
      sMemoryMismatchesD++;
   }
   if (recomp_d.gpr[3] != 55u || recomp_d.gpr[4] != 0u ||
       memory_d != 55u || sPcD != EXIT_ADDR) {
      sExpectedErrors++;
   }

   if (!load_program(sProgramE, WII_ARRAY_SIZE(sProgramE))) {
      sStatus = 18;
      goto done;
   }
   PROBE_UNUSED(wii_mem_write(&sMemory, 0x80001000u, 4, 0));
   wii_cpu recomp_e;
   static vm_recomp dispatcher_e;
   wii_cpu_init(&recomp_e, &sMemory, PROGRAM_ADDR);
   recomp_e.lr = EXIT_ADDR;
   if (!vm_recomp_init(&dispatcher_e, &recomp_e, &sCodegen)) {
      sStatus = 16;
      goto done;
   }
   save_report("running block E");
   const OSTime recomp_start = OSGetSystemTime();
   for (unsigned i = 0; i < 2000000u && recomp_e.halt == WII_HALT_NONE &&
                        recomp_e.pc != EXIT_ADDR; i++) {
      if (!vm_recomp_step(&dispatcher_e)) {
         break;
      }
   }
   sRecompUsE = (uint32_t) OSTicksToMicroseconds(OSGetSystemTime() -
                                                 recomp_start);
   sBlocksE = dispatcher_e.count;
   sInstructionsE = (uint32_t) dispatcher_e.instructions;
   if (sRecompUsE != 0) {
      sRecompMipsE = (uint32_t) ((uint64_t) sInstructionsE * 1000u /
                                 sRecompUsE);
   }
   sPcE = recomp_e.pc;
   sMismatchesE = compare_gprs(&interp_e, &recomp_e);
   uint32_t memory_e = 0;
   PROBE_UNUSED(wii_mem_read(&sMemory, 0x80001000u, 4, &memory_e));
   if (memory_e != interp_memory_e) {
      sMemoryMismatchesE++;
   }
   if (recomp_e.gpr[3] != 1000000u || recomp_e.gpr[4] != 0u ||
       memory_e != 1000000u || sPcE != EXIT_ADDR) {
      sExpectedErrors++;
   }

   sStatus = (sMismatchesA == 0 && sMismatchesB == 0 &&
              sMismatchesC == 0 && sMemoryMismatchesC == 0 &&
              sMismatchesD == 0 && sMemoryMismatchesD == 0 &&
              sMismatchesE == 0 && sMemoryMismatchesE == 0 &&
              sExpectedErrors == 0) ? 0u : 12u;

done:
   save_report("finished");
   print_line("recomp_probe");
   print_line("area=%08X+%08X A=%u B=%u", (unsigned) sAreaBase,
              (unsigned) sAreaSize, (unsigned) sWordsA, (unsigned) sWordsB);
   print_line("A halt=%u pc=%08X mismatches=%u", (unsigned) sHaltA,
              (unsigned) sPcA, (unsigned) sMismatchesA);
   print_line("B halt=%u pc4=%08X pc5=%08X mismatches=%u",
              (unsigned) sHaltB4, (unsigned) sPcB4, (unsigned) sPcB5,
              (unsigned) sMismatchesB);
   print_line("C halt=%u pc=%08X mismatches=%u mask=%08X memory=%u",
              (unsigned) sHaltC, (unsigned) sPcC, (unsigned) sMismatchesC,
              (unsigned) sMismatchMaskC, (unsigned) sMemoryMismatchesC);
   print_line("D blocks=%u instructions=%u pc=%08X mismatches=%u memory=%u",
              (unsigned) sBlocksD, (unsigned) sInstructionsD, (unsigned) sPcD,
              (unsigned) sMismatchesD, (unsigned) sMemoryMismatchesD);
   print_line("E blocks=%u instructions=%u interp=%u.%03u MIPS recomp=%u.%03u MIPS",
              (unsigned) sBlocksE, (unsigned) sInstructionsE,
              (unsigned) (sInterpMipsE / 1000u),
              (unsigned) (sInterpMipsE % 1000u),
              (unsigned) (sRecompMipsE / 1000u),
              (unsigned) (sRecompMipsE % 1000u));
   print_line("expected_errors=%u status=%u", (unsigned) sExpectedErrors,
              (unsigned) sStatus);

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
