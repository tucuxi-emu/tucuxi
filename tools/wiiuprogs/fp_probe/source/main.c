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

/* Paired singles: opcode 4, D = f4, A = f1, B = f2, C = f3. */
#define PS_A(b, c, xo) \
   ((4u << 26) | (4u << 21) | (1u << 16) | ((b) << 11) | ((c) << 6) | ((xo) << 1))
#define PS_X(a, b, xo) \
   ((4u << 26) | (4u << 21) | ((a) << 16) | ((b) << 11) | ((xo) << 1))

static const fp_op k_ps_ops[] = {
   { "ps_add",    PS_A(2u, 0u, 21u), 3 }, { "ps_sub",    PS_A(2u, 0u, 20u), 3 },
   { "ps_mul",    PS_A(0u, 3u, 25u), 5 }, { "ps_div",    PS_A(2u, 0u, 18u), 3 },
   { "ps_muls0",  PS_A(0u, 3u, 12u), 5 }, { "ps_muls1",  PS_A(0u, 3u, 13u), 5 },
   { "ps_madds0", PS_A(2u, 3u, 14u), 7 }, { "ps_madds1", PS_A(2u, 3u, 15u), 7 },
   { "ps_sum0",   PS_A(2u, 3u, 10u), 7 }, { "ps_sum1",   PS_A(2u, 3u, 11u), 7 },
   { "ps_msub",   PS_A(2u, 3u, 28u), 7 }, { "ps_madd",   PS_A(2u, 3u, 29u), 7 },
   { "ps_nmsub",  PS_A(2u, 3u, 30u), 7 }, { "ps_nmadd",  PS_A(2u, 3u, 31u), 7 },
   { "ps_sel",    PS_A(2u, 3u, 23u), 7 }, { "ps_neg",    PS_X(0u, 2u, 40u), 2 },
   { "ps_mr",     PS_X(0u, 2u, 72u), 2 }, { "ps_abs",    PS_X(0u, 2u, 264u), 2 },
   { "ps_nabs",   PS_X(0u, 2u, 136u), 2 },
   { "ps_merge00", PS_X(1u, 2u, 528u), 3 }, { "ps_merge01", PS_X(1u, 2u, 560u), 3 },
   { "ps_merge10", PS_X(1u, 2u, 592u), 3 }, { "ps_merge11", PS_X(1u, 2u, 624u), 3 },
};

/* Operands for paired singles, as single-precision bit patterns. */
static const uint32_t k_singles[] = {
   0x00000000u, 0x80000000u, 0x3F800000u, 0xBF800000u,
   0x3EAAAAABu, /* 1/3 */
   0x3DCCCCCDu, /* 0.1 */
   0xC0F80000u, /* -7.75 */
   0x7F61B1E6u, /* 3e38 */
   0x000116C2u, /* 1e-40, a denormal */
   0x00800000u, /* FLT_MIN */
   0x7F800000u, 0xFF800000u, 0x7FC00000u,
   0x7FA00000u, /* SNaN */
};

/* psq forms: fr = f4, base r4, index r5, GQR0. */
static const struct
{
   const char *name;
   uint32_t word;
} k_psq_ops[] = {
   { "psq_l",      0xE0840000u }, { "psq_l w=1",  0xE0848000u },
   { "psq_lu",     0xE4840008u }, { "psq_lx",     0x1084280Cu },
   { "psq_st",     0xF0840000u }, { "psq_st w=1", 0xF0848000u },
   { "psq_stu",    0xF4840008u }, { "psq_stx",    0x1084280Eu },
};

#define PSQ_ADDR 0x80004000u

static uint32_t s_table[WII_RECOMP_RAM_ENTRIES];
static void (*s_ps_code[COUNT(k_ps_ops)])(wii_cpu *);
static void (*s_psq_code[COUNT(k_psq_ops)])(wii_cpu *);
static void (*s_lfd_code)(wii_cpu *);
static unsigned s_helper_calls;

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

/** @brief Emit one or two guest instructions and a blr, fully natively. */
static void (*compile_block(uint32_t first, uint32_t second,
                            const wii_recomp_ops *ops))(wii_cpu *)
{
   const uint32_t end = second ? PROGRAM_ADDR + 8u : PROGRAM_ADDR + 4u;
   wii_recomp_block block;
   wii_recomp_emitter emitter;

   if (!wii_recomp_is_native(first) ||
       !wii_mem_write(&s_memory, PROGRAM_ADDR, 4, first) ||
       (second && !wii_mem_write(&s_memory, PROGRAM_ADDR + 4u, 4, second)) ||
       !wii_mem_write(&s_memory, end, 4, 0x4E800020u) ||
       !wii_recomp_discover(&s_memory, PROGRAM_ADDR, &block)) {
      return NULL;
   }
   wii_recomp_emitter_init(&emitter, s_words, COUNT(s_words));
   if (!wii_recomp_emit_block(&emitter, &block, ops) || emitter.overflow ||
       emitter.helper_count != 0) {
      return NULL;
   }
   void *code = vm_codegen_alloc(&s_codegen, emitter.count * 4u, 32);
   if (!code) {
      return NULL;
   }
   memcpy(code, s_words, emitter.count * 4u);
   return (void (*)(wii_cpu *)) code;
}

static bool
compile(unsigned index, const wii_recomp_ops *ops)
{
   s_code[index] = compile_block(k_ops[index].word, 0, ops);
   return s_code[index] != NULL;
}

static bool
compile_paired(const wii_recomp_ops *ops)
{
   for (unsigned i = 0; i < COUNT(k_ps_ops); i++) {
      s_ps_code[i] = compile_block(k_ps_ops[i].word, 0, ops);
      if (!s_ps_code[i]) {
         report("error: %s did not compile natively", k_ps_ops[i].name);
         return false;
      }
   }
   for (unsigned i = 0; i < COUNT(k_psq_ops); i++) {
      s_psq_code[i] = compile_block(k_psq_ops[i].word, 0, ops);
      if (!s_psq_code[i]) {
         report("error: %s did not compile natively", k_psq_ops[i].name);
         return false;
      }
   }
   /* fmr f9, f8 loads an unrelated double just before ps_mr f4, f2. */
   s_lfd_code = compile_block(0xFD204090u, PS_X(0u, 2u, 72u), ops);
   if (!s_lfd_code) {
      report("error: fmr + ps_mr did not compile natively");
   }
   return s_lfd_code != NULL;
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

/** @brief The double an lfs makes of @p bits, without touching the FPU. */
static uint64_t
widen(uint32_t bits)
{
   const uint64_t sign = (uint64_t) (bits >> 31) << 63;
   int exponent = (int) ((bits >> 23) & 0xFFu);
   uint32_t fraction = bits & 0x7FFFFFu;

   if (exponent == 0xFF) {
      return sign | (0x7FFull << 52) | ((uint64_t) fraction << 29);
   }
   if (exponent == 0) {
      if (fraction == 0) {
         return sign;
      }
      exponent = 1;
      while ((fraction & 0x800000u) == 0) {
         fraction <<= 1;
         exponent--;
      }
      fraction &= 0x7FFFFFu;
   }
   return sign | ((uint64_t) (exponent + 896) << 52) | ((uint64_t) fraction << 29);
}

static uint64_t
double_bits(double value)
{
   uint64_t bits;
   memcpy(&bits, &value, sizeof(bits));
   return bits;
}

static void
set_fpr(wii_cpu *cpu, unsigned reg, uint64_t ps0, uint64_t ps1)
{
   memcpy(&cpu->fpr[reg], &ps0, sizeof(ps0));
   memcpy(&cpu->ps1[reg], &ps1, sizeof(ps1));
}

static void
reset_cpu(wii_cpu *cpu, uint32_t mode)
{
   cpu->pc = PROGRAM_ADDR;
   cpu->lr = EXIT_ADDR;
   cpu->recomp_budget = 8;
   cpu->cr = 0;
   cpu->fpscr = mode;
}

/** @brief The second slot's operand, so that the two lanes differ. */
static uint32_t
lane1(unsigned index, unsigned offset)
{
   return k_singles[(index + offset) % COUNT(k_singles)];
}

typedef struct
{
   uint32_t cases, results, fpscrs, fpscr_bits;
   bool have_example;
   uint32_t a, b, c, mode, host_fpscr, interp_fpscr;
   uint64_t host[2], interp[2];
} ps_result;

static void
run_ps_case(unsigned index, uint32_t mode, const unsigned *operand, ps_result *result)
{
   static wii_cpu host, interp;
   static bool ready;

   if (!ready) {
      wii_cpu_init(&host, &s_memory, PROGRAM_ADDR);
      wii_cpu_init(&interp, &s_memory, PROGRAM_ADDR);
      ready = true;
   }
   wii_cpu *const both[2] = { &host, &interp };
   for (unsigned i = 0; i < 2; i++) {
      wii_cpu *cpu = both[i];
      reset_cpu(cpu, mode);
      set_fpr(cpu, 1, widen(k_singles[operand[0]]), widen(lane1(operand[0], 5)));
      set_fpr(cpu, 2, widen(k_singles[operand[1]]), widen(lane1(operand[1], 9)));
      set_fpr(cpu, 3, widen(k_singles[operand[2]]), widen(lane1(operand[2], 3)));
      set_fpr(cpu, 4, 0, 0);
   }
   s_ps_code[index](&host);
   (void) wii_cpu_execute(&interp, k_ps_ops[index].word);

   const uint64_t host_bits[2] = { double_bits(host.fpr[4]), double_bits(host.ps1[4]) };
   const uint64_t interp_bits[2] = { double_bits(interp.fpr[4]), double_bits(interp.ps1[4]) };
   const bool bad = host_bits[0] != interp_bits[0] || host_bits[1] != interp_bits[1];
   const uint32_t fpscr_bits = host.fpscr ^ interp.fpscr;

   result->cases++;
   result->results += bad;
   result->fpscrs += fpscr_bits != 0;
   result->fpscr_bits |= fpscr_bits;
   if ((bad && (!result->have_example || (result->host[0] == result->interp[0] &&
                                          result->host[1] == result->interp[1]))) ||
       (!result->have_example && fpscr_bits != 0)) {
      result->have_example = true;
      result->a = operand[0];
      result->b = operand[1];
      result->c = operand[2];
      result->mode = mode;
      result->host_fpscr = host.fpscr;
      result->interp_fpscr = interp.fpscr;
      memcpy(result->host, host_bits, sizeof(host_bits));
      memcpy(result->interp, interp_bits, sizeof(interp_bits));
   }
}

static void
run_ps_op(unsigned index)
{
   const unsigned used = k_ps_ops[index].operands;
   const unsigned n = COUNT(k_singles);
   ps_result results[2];
   memset(results, 0, sizeof(results));

   for (uint32_t mode = 0; mode < 8; mode++) { /* NI and RN */
      for (unsigned a = 0; a < ((used & 1u) ? n : 1u); a++) {
         for (unsigned b = 0; b < ((used & 2u) ? n : 1u); b++) {
            for (unsigned c = 0; c < ((used & 4u) ? n : 1u); c++) {
               const unsigned operand[3] = { a, b, c };
               run_ps_case(index, mode, operand, &results[(mode >> 2) & 1u]);
            }
         }
      }
   }
   for (unsigned ni = 0; ni < 2; ni++) {
      const ps_result *r = &results[ni];
      report("%-10s ni=%u cases=%u result=%u fpscr=%u(%08X)", k_ps_ops[index].name, ni,
             (unsigned) r->cases, (unsigned) r->results, (unsigned) r->fpscrs,
             (unsigned) r->fpscr_bits);
      if (r->have_example) {
         report("  e.g. rn=%u a=%08X,%08X b=%08X,%08X c=%08X,%08X", (unsigned) (r->mode & 3u),
                (unsigned) k_singles[r->a], (unsigned) lane1(r->a, 5),
                (unsigned) k_singles[r->b], (unsigned) lane1(r->b, 9),
                (unsigned) k_singles[r->c], (unsigned) lane1(r->c, 3));
         report("       console=%016llX,%016llX/%08X", (unsigned long long) r->host[0],
                (unsigned long long) r->host[1], (unsigned) r->host_fpscr);
         report("        interp=%016llX,%016llX/%08X", (unsigned long long) r->interp[0],
                (unsigned long long) r->interp[1], (unsigned) r->interp_fpscr);
      }
   }
}

/**
 * @brief The emitter's pair load and store, written out, right after an
 *        unrelated lfd. The .long words are lfd/ps_merge00 f1,f1,f4 and
 *        ps_merge11 f1,f1,f1.
 */
static void
pair_round_trip(const uint64_t *junk, const uint64_t *in, uint64_t *out)
{
   __asm__ volatile("lfd 4,0(%0)\n\t"
                    "lfd 1,0(%0)\n\t"
                    "lfd 5,0(%0)\n\t"
                    "lfd 1,0(%1)\n\t"
                    "lfd 4,8(%1)\n\t"
                    ".long 0x10212420\n\t"
                    "stfd 1,0(%2)\n\t"
                    ".long 0x10210CE0\n\t"
                    "stfd 1,8(%2)\n\t"
                    :
                    : "b"(junk), "b"(in), "b"(out)
                    : "fr1", "fr4", "fr5", "memory");
}

/** @brief What the second slot holds after an lfd alone; for information. */
static uint64_t
second_slot_after_lfd(const uint64_t *value)
{
   static uint64_t out __attribute__((aligned(8)));

   __asm__ volatile("lfd 1,0(%0)\n\t"
                    ".long 0x10210CE0\n\t" /* ps_merge11 f1,f1,f1 */
                    "stfd 1,0(%1)\n\t"
                    :
                    : "b"(value), "b"(&out)
                    : "fr1", "memory");
   return out;
}

static void
run_pairs(void)
{
   static uint64_t junk __attribute__((aligned(8))) = 0x400921FB54442D18u; /* pi */
   static uint64_t in[2] __attribute__((aligned(8)));
   static uint64_t out[2] __attribute__((aligned(8)));
   static wii_cpu cpu;
   const unsigned n = COUNT(k_singles);
   unsigned asm_cases = 0, asm_bad = 0, block_cases = 0, block_bad = 0;

   wii_cpu_init(&cpu, &s_memory, PROGRAM_ADDR);
   for (unsigned a = 0; a < n; a++) {
      for (unsigned b = 0; b < n; b++) {
         in[0] = widen(k_singles[a]);
         in[1] = widen(k_singles[b]);
         pair_round_trip(&junk, in, out);
         asm_cases++;
         if (out[0] != in[0] || out[1] != in[1]) {
            if (asm_bad == 0) {
               report("  pair e.g. in=%016llX,%016llX", (unsigned long long) in[0],
                      (unsigned long long) in[1]);
               report("           out=%016llX,%016llX", (unsigned long long) out[0],
                      (unsigned long long) out[1]);
            }
            asm_bad++;
         }
         for (uint32_t ni = 0; ni < 2; ni++) {
            reset_cpu(&cpu, ni << 2);
            set_fpr(&cpu, 2, in[0], in[1]);
            set_fpr(&cpu, 4, 0, 0);
            set_fpr(&cpu, 8, junk, junk);
            s_lfd_code(&cpu);
            block_cases++;
            if (double_bits(cpu.fpr[4]) != in[0] || double_bits(cpu.ps1[4]) != in[1]) {
               if (block_bad == 0) {
                  report("  block e.g. in=%016llX,%016llX ni=%u", (unsigned long long) in[0],
                         (unsigned long long) in[1], (unsigned) ni);
                  report("            out=%016llX,%016llX",
                         (unsigned long long) double_bits(cpu.fpr[4]),
                         (unsigned long long) double_bits(cpu.ps1[4]));
               }
               block_bad++;
            }
         }
      }
   }
   report("pair lfd/merge round trip after lfd: cases=%u differ=%u", asm_cases, asm_bad);
   report("emitted fmr+ps_mr round trip:        cases=%u differ=%u", block_cases,
          block_bad);

   /* Not singles: what the hardware does where the interpreter rounds. */
   in[0] = 0x3FD5555555555555u; /* 1/3 */
   in[1] = 0x3FD5555555555555u;
   pair_round_trip(&junk, in, out);
   report("info: pair of 1/3 doubles -> %016llX,%016llX", (unsigned long long) out[0],
          (unsigned long long) out[1]);
   report("info: ps1 after lfd of pi alone = %016llX",
          (unsigned long long) second_slot_after_lfd(&junk));
}

static bool
counted_execute(wii_cpu *cpu, uint32_t pc, uint32_t instruction)
{
   s_helper_calls++;
   return wii_recomp_execute(cpu, pc, instruction);
}

static void
fill_data(const uint32_t *words)
{
   for (uint32_t i = 0; i < 4; i++) {
      (void) wii_mem_write(&s_memory, PSQ_ADDR + i * 4u, 4, words[i]);
   }
}

static void
read_data(uint32_t *words)
{
   for (uint32_t i = 0; i < 4; i++) {
      (void) wii_mem_read(&s_memory, PSQ_ADDR + i * 4u, 4, &words[i]);
   }
}

/**
 * @brief Run one psq form both ways over a pair of values.
 *
 * @return true if registers or memory differ.
 */
static bool
run_psq_case(unsigned index, uint32_t ni, uint64_t ps0, uint64_t ps1,
             uint32_t mem0, uint32_t mem1, bool example)
{
   static wii_cpu cpus[2];
   static bool ready;
   const uint32_t before[4] = { mem0, mem1, mem0, mem1 };
   uint32_t after[2][4];

   for (unsigned side = 0; side < 2; side++) {
      wii_cpu *cpu = &cpus[side];
      if (!ready) {
         wii_cpu_init(cpu, &s_memory, PROGRAM_ADDR);
      }
      reset_cpu(cpu, ni << 2);
      cpu->gpr[4] = PSQ_ADDR;
      cpu->gpr[5] = 8;
      set_fpr(cpu, 4, ps0, ps1);
      fill_data(before);
      if (side == 0) {
         s_psq_code[index](cpu);
      } else {
         (void) wii_cpu_execute(cpu, k_psq_ops[index].word);
      }
      read_data(after[side]);
   }
   ready = true;

   const uint64_t h0 = double_bits(cpus[0].fpr[4]), h1 = double_bits(cpus[0].ps1[4]);
   const uint64_t i0 = double_bits(cpus[1].fpr[4]), i1 = double_bits(cpus[1].ps1[4]);
   const bool bad = h0 != i0 || h1 != i1 || cpus[0].gpr[4] != cpus[1].gpr[4] ||
                    memcmp(after[0], after[1], sizeof(after[0])) != 0;
   if (bad && example) {
      report("  e.g. in regs=%016llX,%016llX mem=%08X,%08X", (unsigned long long) ps0,
             (unsigned long long) ps1, (unsigned) mem0, (unsigned) mem1);
      report("       console=%016llX,%016llX mem=%08X,%08X,%08X,%08X", (unsigned long long) h0,
             (unsigned long long) h1, (unsigned) after[0][0], (unsigned) after[0][1],
             (unsigned) after[0][2], (unsigned) after[0][3]);
      report("        interp=%016llX,%016llX mem=%08X,%08X,%08X,%08X", (unsigned long long) i0,
             (unsigned long long) i1, (unsigned) after[1][0], (unsigned) after[1][1],
             (unsigned) after[1][2], (unsigned) after[1][3]);
   }
   return bad;
}

static void
run_psq(void)
{
   const unsigned n = COUNT(k_singles);

   for (unsigned index = 0; index < COUNT(k_psq_ops); index++) {
      for (uint32_t ni = 0; ni < 2; ni++) {
         unsigned cases = 0, bad = 0;
         s_helper_calls = 0;
         for (unsigned a = 0; a < n; a++) {
            const uint32_t first = k_singles[a];
            const uint32_t second = lane1(a, 5);
            bad += run_psq_case(index, ni, widen(first), widen(second), first, second, bad == 0);
            cases++;
         }
         /* helper is nonzero if the inline path was not taken. */
         report("%-10s ni=%u cases=%u differ=%u helper=%u", k_psq_ops[index].name,
                (unsigned) ni, cases, bad, s_helper_calls);
      }
   }
   /* Stores of doubles that are not singles: stfs truncates, C rounds. */
   for (uint32_t ni = 0; ni < 2; ni++) {
      const uint64_t third = 0x3FD5555555555555u;
      const uint64_t tiny = 0x37A16C262777579Cu; /* 1e-40 */
      report("info: psq_st of doubles 1/3, 1e-40, ni=%u", (unsigned) ni);
      if (!run_psq_case(4, ni, third, tiny, 0, 0, true)) {
         report("       same as the interpreter");
      }
   }
}

static void
run_paired(void)
{
   /* A console without paired singles enabled for apps stops at the first
    * one, so say where we are before it. */
   report("paired singles next; if the report ends here, ps instructions fault");
   run_pairs();
   WHBLogConsoleDraw();
   for (unsigned i = 0; i < COUNT(k_ps_ops); i++) {
      run_ps_op(i);
      WHBLogConsoleDraw();
   }
   run_psq();
}

static bool
run_probe(void)
{
   const uint32_t before = host_fpscr();
   wii_recomp_ops ops = {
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
   /* Paired singles: inline RAM for the low 8 MiB, counting helper calls. */
   ops.native_fp |= WII_RECOMP_NATIVE_PS;
   ops.execute = (uint32_t) (uintptr_t) &counted_execute;
   s_table[0x80000000u >> 23] = (uint32_t) (uintptr_t) mem1 - 0x80000000u;
   ops.ram_table = (uint32_t) (uintptr_t) s_table;
   if (!compile_paired(&ops)) {
      return false;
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
   run_paired();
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
