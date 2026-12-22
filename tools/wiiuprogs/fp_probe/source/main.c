/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * fp_probe — run natively emitted FP operations on the console's FPU and
 * compare result, FPSCR and CR with the interpreter. See README.md.
 */

#include <malloc.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <whb/log.h>
#include <whb/log_console.h>
#include <whb/proc.h>
#include <whb/sdcard.h>

#include "vm/codegen.h"
#include "wii/cpu.h"
#include "wii/memory.h"
#include "wii/recomp.h"
#include "wii/recomp_emit.h"
#include "wii/recomp_mem.h"

#define MEM_SIZE     0x00100000u
#define PROGRAM_ADDR 0x80003100u
#define EXIT_ADDR    0x80006000u
#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

typedef struct
{
   const char *name;
   uint32_t word;     /* D = f4, A = f1, B = f2, C = f3 */
   uint8_t operands;  /* bit 0: A, bit 1: B, bit 2: C */
} fp_op;

static const fp_op k_ops[] = {
   { "fadds",   0xEC81102Au, 3 }, { "fsubs",   0xEC811028u, 3 },
   { "fmuls",   0xEC8100F2u, 5 }, { "fdivs",   0xEC811024u, 3 },
   { "fmadds",  0xEC8110FAu, 7 }, { "fmsubs",  0xEC8110F8u, 7 },
   { "fnmadds", 0xEC8110FEu, 7 }, { "fnmsubs", 0xEC8110FCu, 7 },
   { "fadd",    0xFC81102Au, 3 }, { "fsub",    0xFC811028u, 3 },
   { "fmul",    0xFC8100F2u, 5 }, { "fdiv",    0xFC811024u, 3 },
   { "fmadd",   0xFC8110FAu, 7 }, { "fmsub",   0xFC8110F8u, 7 },
   { "fnmadd",  0xFC8110FEu, 7 }, { "fnmsub",  0xFC8110FCu, 7 },
   { "fsel",    0xFC8110EEu, 7 }, { "frsp",    0xFC801018u, 2 },
   { "fctiw",   0xFC80101Cu, 2 }, { "fctiwz",  0xFC80101Eu, 2 },
   { "fmr",     0xFC801090u, 2 }, { "fneg",    0xFC801050u, 2 },
   { "fabs",    0xFC801210u, 2 }, { "fnabs",   0xFC801110u, 2 },
   { "fcmpu",   0xFC811000u, 3 }, { "fcmpo",   0xFC811040u, 3 },
};

static const uint64_t k_values[] = {
   0x0000000000000000u, /* 0 */
   0x8000000000000000u, /* -0 */
   0x3FF0000000000000u, /* 1 */
   0xBFF0000000000000u, /* -1 */
   0x3FD5555555555555u, /* 1/3 */
   0x3FB99999A0000000u, /* 0.1 as a single */
   0x3FF0000010000000u, /* 1 + 2^-24: halfway between two singles */
   0xC01F000000000000u, /* -7.75 */
   0x41E65A0BC0000000u, /* 3.0e9: beyond an int32 */
   0x7E37E43C8800759Cu, /* 1e300: beyond a single */
   0x7FEFFFFFFFFFFFFFu, /* DBL_MAX */
   0x37A16C262777579Cu, /* 1e-40: a single denormal */
   0x000012688B70E62Bu, /* 1e-310: a double denormal */
   0x0010000000000000u, /* DBL_MIN */
   0x7FF0000000000000u, /* infinity */
   0xFFF0000000000000u, /* -infinity */
   0x7FF8000000000000u, /* QNaN */
   0x7FF4000000000000u, /* SNaN */
};

typedef struct
{
   uint32_t cases, results, fpscrs, crs;
   uint32_t fpscr_bits; /* every FPSCR bit that differed */
   bool have_example;
   uint64_t a, b, c, host, interp;
   uint32_t mode, host_fpscr, interp_fpscr;
} fp_result;

static char s_path[320];
static bool s_sd;
static wii_memory s_memory;
static vm_codegen s_codegen;
static uint32_t s_words[WII_RECOMP_MAX_CODE_WORDS];
static void (*s_code[COUNT(k_ops)])(wii_cpu *);
static fp_result s_results[COUNT(k_ops)][2];

/** @brief Add a line to the log and the report, which is closed each time so
 *         that a crash leaves what came before it. */
static void
report(const char *fmt, ...)
{
   char line[200];
   va_list args;
   va_start(args, fmt);
   vsnprintf(line, sizeof(line), fmt, args);
   va_end(args);
   WHBLogPrint(line);
   if (s_sd) {
      FILE *file = fopen(s_path, "a");
      if (file) {
         fprintf(file, "%s\n", line);
         fclose(file);
      }
   }
}

static uint32_t
host_fpscr(void)
{
   union { double value; uint32_t words[2]; } raw;
   __asm__ volatile("mffs %0" : "=d"(raw.value));
   return raw.words[1];
}

static bool
compile(unsigned index, const wii_recomp_ops *ops)
{
   wii_recomp_block block;
   wii_recomp_emitter emitter;

   if (!wii_recomp_is_native(k_ops[index].word) ||
       !wii_mem_write(&s_memory, PROGRAM_ADDR, 4, k_ops[index].word) ||
       !wii_mem_write(&s_memory, PROGRAM_ADDR + 4u, 4, 0x4E800020u) ||
       !wii_recomp_discover(&s_memory, PROGRAM_ADDR, &block)) {
      return false;
   }
   wii_recomp_emitter_init(&emitter, s_words, COUNT(s_words));
   if (!wii_recomp_emit_block(&emitter, &block, ops) || emitter.overflow ||
       emitter.helper_count != 0) {
      return false;
   }
   void *code = vm_codegen_alloc(&s_codegen, emitter.count * 4u, 32);
   if (!code) {
      return false;
   }
   memcpy(code, s_words, emitter.count * 4u);
   s_code[index] = (void (*)(wii_cpu *)) code;
   return true;
}

static void
run_case(unsigned index, uint32_t mode, uint64_t a, uint64_t b, uint64_t c)
{
   static wii_cpu host, interp;
   static bool ready;
   fp_result *result = &s_results[index][(mode >> 2) & 1u];

   if (!ready) {
      wii_cpu_init(&host, &s_memory, PROGRAM_ADDR);
      wii_cpu_init(&interp, &s_memory, PROGRAM_ADDR);
      ready = true;
   }
   wii_cpu *const both[2] = { &host, &interp };
   for (unsigned i = 0; i < 2; i++) {
      wii_cpu *cpu = both[i];
      cpu->pc = PROGRAM_ADDR;
      cpu->lr = EXIT_ADDR;
      cpu->recomp_budget = 1;
      cpu->cr = 0;
      cpu->fpscr = mode;
      /* Copied as integers: a double register could quieten an SNaN. */
      memcpy(&cpu->fpr[1], &a, sizeof(a));
      memcpy(&cpu->fpr[2], &b, sizeof(b));
      memcpy(&cpu->fpr[3], &c, sizeof(c));
      cpu->fpr[4] = 0.0;
      cpu->ps1[4] = 0.0;
   }
   s_code[index](&host);
   (void) wii_cpu_execute(&interp, k_ops[index].word);

   uint64_t host_bits, interp_bits, host_ps1, interp_ps1;
   memcpy(&host_bits, &host.fpr[4], 8);
   memcpy(&interp_bits, &interp.fpr[4], 8);
   memcpy(&host_ps1, &host.ps1[4], 8);
   memcpy(&interp_ps1, &interp.ps1[4], 8);
   if (k_ops[index].word == 0xFC80101Cu || k_ops[index].word == 0xFC80101Eu) {
      /* The upper word of an integer conversion is undefined. */
      host_bits &= 0xFFFFFFFFu;
      interp_bits &= 0xFFFFFFFFu;
   }
   const bool bad_result = host_bits != interp_bits || host_ps1 != interp_ps1;
   const uint32_t fpscr_bits = host.fpscr ^ interp.fpscr;
   const bool bad_cr = host.cr != interp.cr;

   result->cases++;
   result->results += bad_result;
   result->fpscrs += fpscr_bits != 0;
   result->fpscr_bits |= fpscr_bits;
   result->crs += bad_cr;
   /* A wrong result makes the better example than a wrong status. */
   if ((bad_result && (!result->have_example || result->host == result->interp)) ||
       (!result->have_example && (fpscr_bits != 0 || bad_cr))) {
      result->have_example = true;
      result->a = a;
      result->b = b;
      result->c = c;
      result->mode = mode;
      result->host = host_bits;
      result->interp = interp_bits;
      result->host_fpscr = host.fpscr;
      result->interp_fpscr = interp.fpscr;
   }
}

static void
run_op(unsigned index)
{
   const unsigned used = k_ops[index].operands;
   const unsigned na = (used & 1u) ? COUNT(k_values) : 1u;
   const unsigned nb = (used & 2u) ? COUNT(k_values) : 1u;
   const unsigned nc = (used & 4u) ? COUNT(k_values) : 1u;

   for (uint32_t mode = 0; mode < 8; mode++) { /* NI and RN */
      for (unsigned a = 0; a < na; a++) {
         for (unsigned b = 0; b < nb; b++) {
            for (unsigned c = 0; c < nc; c++) {
               run_case(index, mode, k_values[a], k_values[b], k_values[c]);
            }
         }
      }
   }
   for (unsigned ni = 0; ni < 2; ni++) {
      const fp_result *r = &s_results[index][ni];
      report("%-7s ni=%u cases=%u result=%u fpscr=%u(%08X) cr=%u", k_ops[index].name, ni,
             (unsigned) r->cases, (unsigned) r->results, (unsigned) r->fpscrs,
             (unsigned) r->fpscr_bits, (unsigned) r->crs);
      if (r->have_example) {
         report("  e.g. rn=%u a=%016llX b=%016llX c=%016llX", (unsigned) (r->mode & 3u),
                (unsigned long long) r->a, (unsigned long long) r->b,
                (unsigned long long) r->c);
         report("       console=%016llX/%08X interp=%016llX/%08X",
                (unsigned long long) r->host, (unsigned) r->host_fpscr,
                (unsigned long long) r->interp, (unsigned) r->interp_fpscr);
      }
   }
}

static bool
run_probe(void)
{
   const uint32_t before = host_fpscr();
   const wii_recomp_ops ops = {
      .load = (uint32_t) (uintptr_t) &wii_recomp_load,
      .store = (uint32_t) (uintptr_t) &wii_recomp_store,
      .execute = (uint32_t) (uintptr_t) &wii_recomp_execute,
      .fp = (uint32_t) (uintptr_t) &wii_recomp_fp,
      .native_fp = WII_RECOMP_NATIVE_FP | (before & 0xFu),
   };
   uint8_t *mem1 = memalign(64, MEM_SIZE);
   uint8_t *mem2 = memalign(64, MEM_SIZE);

   if (!mem1 || !mem2 || !wii_memory_init(&s_memory, mem1, MEM_SIZE, mem2, MEM_SIZE)) {
      report("error: guest memory");
      return false;
   }
   if (!vm_codegen_init(&s_codegen, 256u * 1024u)) {
      report("error: no codegen area");
      return false;
   }
   for (unsigned i = 0; i < COUNT(k_ops); i++) {
      if (!compile(i, &ops)) {
         report("error: %s did not compile natively", k_ops[i].name);
         return false;
      }
   }
   if (!vm_codegen_close(&s_codegen)) {
      report("error: codegen area not executable");
      return false;
   }
   const OSTime start = OSGetSystemTime();
   for (unsigned i = 0; i < COUNT(k_ops); i++) {
      run_op(i);
      WHBLogConsoleDraw();
   }
   const uint32_t after = host_fpscr();
   report("host fpscr before=%08X after=%08X mode %s", (unsigned) before, (unsigned) after,
          ((before ^ after) & 0xFFu) == 0 ? "kept" : "CHANGED");
   report("finished in %u ms", (unsigned) OSTicksToMilliseconds(OSGetSystemTime() - start));
   return true;
}

int
main(int argc, char **argv)
{
   (void) argc;
   (void) argv;
   WHBProcInit();
   WHBLogConsoleInit();
   s_sd = WHBMountSdCard();
   if (s_sd) {
      snprintf(s_path, sizeof(s_path), "%s/fp_probe.txt", WHBGetSdCardMountPath());
      remove(s_path);
   }
   report("fp_probe: console FPU against the interpreter");
   WHBLogConsoleDraw();
   run_probe();
   report("press HOME to leave");

   while (WHBProcIsRunning()) {
      WHBLogConsoleDraw();
      OSSleepTicks(OSMillisecondsToTicks(50));
   }
   (void) vm_codegen_release(&s_codegen);
   if (s_sd) {
      WHBUnmountSdCard();
   }
   WHBLogConsoleFree();
   WHBProcShutdown();
   return 0;
}
