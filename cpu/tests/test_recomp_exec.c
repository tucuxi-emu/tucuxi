/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wii/cpu.h"
#include "wii/recomp.h"
#include "wii/recomp_emit.h"
#include "wii/recomp_mem.h"

/*
 * End-to-end tests for blocks that call helpers. The emitted code is
 * PowerPC, so the interpreter runs it as the "host" CPU, as in
 * test_recomp_emit.c. The helpers are C, so their addresses are stubs: when
 * the host reaches one, the bridge copies the guest registers from the
 * mirror in guest memory into a real wii_cpu, calls the C helper with the
 * host's argument registers, copies the registers back and returns to the
 * host's LR with the result in r3.
 *
 * Every test also runs the guest program through the plain interpreter from
 * the same state, and the two results must be identical: the recompiled
 * block is checked against the reference, not against expectations written
 * from the emitter.
 */

#define GUEST_ADDR  0x80003100u
#define EXIT_ADDR   0x80006000u
#define STUB_LOAD   0x80007000u
#define STUB_STORE  0x80007100u
#define STUB_EXEC   0x80007200u
#define STUB_FP     0x80007300u
#define DATA_ADDR   0x80008000u
#define CODE_ADDR   0x80010000u
#define MIRROR_ADDR 0x80020000u
#define STACK_ADDR  0x80030000u
#define TABLE_ADDR  0x80090000u
#define SAVED_R30   0x5AFE0030u

static const wii_recomp_ops k_ops = { STUB_LOAD, STUB_STORE, STUB_EXEC,
                                      STUB_FP, 0, 0, 0, 0 };
/* The same with RAM accesses inline: guest 0x80000000-0x807FFFFF is reached
 * through the uncached window, which stands for a different host address. */
static const wii_recomp_ops k_inline_ops = { STUB_LOAD, STUB_STORE, STUB_EXEC,
                                             STUB_FP, TABLE_ADDR,
                                             WII_RECOMP_NATIVE_FP, 0, 0 };
/* Native arithmetic with every memory access through a helper. */
static const wii_recomp_ops k_fp_ops = { STUB_LOAD, STUB_STORE, STUB_EXEC,
                                         STUB_FP, 0, WII_RECOMP_NATIVE_FP, 0,
                                         0 };
/* Native paired singles too, with inline RAM accesses. */
static const wii_recomp_ops k_ps_ops = {
   STUB_LOAD, STUB_STORE, STUB_EXEC, STUB_FP, TABLE_ADDR,
   WII_RECOMP_NATIVE_FP | WII_RECOMP_NATIVE_PS, 0, 0 };
static unsigned s_memory_calls;
static unsigned s_execute_calls;
/* ::wii_recomp_ops.optimise for the blocks under test. */
static uint32_t s_optimise;
/* The values every test is run with: plain code, then each set of flags. */
static const uint32_t k_optimise[] = { 0, WII_RECOMP_OPT_REGS,
                                       WII_RECOMP_OPT_CR, WII_RECOMP_OPT_EXITS,
                                       WII_RECOMP_OPT_REGS |
                                          WII_RECOMP_OPT_EXITS,
                                       WII_RECOMP_OPT_ALL };
#define SAVED_CACHE 0x5AFE0000u /* plus the register number */

typedef struct exec_side
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_cpu cpu;
} exec_side;

typedef void (*setup_fn)(wii_cpu *cpu, wii_memory *memory);

static void
side_init(exec_side *side, const uint32_t *program, size_t count,
          setup_fn setup)
{
   side->mem1 = calloc(1, 0x100000);
   side->mem2 = calloc(1, 0x100000);
   WII_CHECK(side->mem1 != NULL);
   WII_CHECK(side->mem2 != NULL);
   WII_CHECK(wii_memory_init(&side->memory, side->mem1, 0x100000,
                             side->mem2, 0x100000));
   for (size_t i = 0; i < count; i++) {
      WII_CHECK(wii_mem_write(&side->memory, GUEST_ADDR + (uint32_t) i * 4u,
                              4, program[i]));
   }
   wii_cpu_init(&side->cpu, &side->memory, GUEST_ADDR);
   side->cpu.gpr[1] = 0x80040000u;
   side->cpu.lr = 0x80005000u;
   if (setup) {
      setup(&side->cpu, &side->memory);
   }
}

static void
side_free(exec_side *side)
{
   free(side->mem1);
   free(side->mem2);
}

/* --- Mirror of wii_cpu in guest memory (big-endian, host offsets). --- */

static void
put32(wii_memory *memory, size_t offset, uint32_t value)
{
   WII_CHECK(wii_mem_write(memory, MIRROR_ADDR + (uint32_t) offset, 4, value));
}

static uint32_t
get32(wii_memory *memory, size_t offset)
{
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(memory, MIRROR_ADDR + (uint32_t) offset, 4, &value));
   return value;
}

static void
put_double(wii_memory *memory, size_t offset, double value)
{
   uint64_t bits;
   memcpy(&bits, &value, sizeof(bits));
   put32(memory, offset, (uint32_t) (bits >> 32));
   put32(memory, offset + 4, (uint32_t) bits);
}

static double
get_double(wii_memory *memory, size_t offset)
{
   const uint64_t bits = ((uint64_t) get32(memory, offset) << 32) |
                         get32(memory, offset + 4);
   double value;
   memcpy(&value, &bits, sizeof(value));
   return value;
}

/* The 32-bit scalar fields the helpers and the emitted code can touch. */
static const size_t k_scalars[] = {
   offsetof(wii_cpu, fpscr), offsetof(wii_cpu, pc),   offsetof(wii_cpu, lr),
   offsetof(wii_cpu, ctr),   offsetof(wii_cpu, cr),   offsetof(wii_cpu, xer),
   offsetof(wii_cpu, msr),   offsetof(wii_cpu, srr0), offsetof(wii_cpu, srr1),
   offsetof(wii_cpu, dsisr), offsetof(wii_cpu, dar),  offsetof(wii_cpu, dec),
};

static uint32_t *
scalar(wii_cpu *cpu, size_t offset)
{
   return (uint32_t *) ((uint8_t *) cpu + offset);
}

static void
mirror_from_cpu(wii_memory *memory, wii_cpu *cpu)
{
   for (unsigned i = 0; i < 32; i++) {
      put32(memory, offsetof(wii_cpu, gpr) + i * 4u, cpu->gpr[i]);
      put_double(memory, offsetof(wii_cpu, fpr) + i * 8u, cpu->fpr[i]);
      put_double(memory, offsetof(wii_cpu, ps1) + i * 8u, cpu->ps1[i]);
   }
   for (size_t i = 0; i < WII_ARRAY_SIZE(k_scalars); i++) {
      put32(memory, k_scalars[i], *scalar(cpu, k_scalars[i]));
   }
   for (unsigned i = 0; i < 0x40; i++) {
      put32(memory, offsetof(wii_cpu, spr_high) + i * 4u, cpu->spr_high[i]);
   }
}

static void
cpu_from_mirror(wii_memory *memory, wii_cpu *cpu)
{
   for (unsigned i = 0; i < 32; i++) {
      cpu->gpr[i] = get32(memory, offsetof(wii_cpu, gpr) + i * 4u);
      cpu->fpr[i] = get_double(memory, offsetof(wii_cpu, fpr) + i * 8u);
      cpu->ps1[i] = get_double(memory, offsetof(wii_cpu, ps1) + i * 8u);
   }
   for (size_t i = 0; i < WII_ARRAY_SIZE(k_scalars); i++) {
      *scalar(cpu, k_scalars[i]) = get32(memory, k_scalars[i]);
   }
   for (unsigned i = 0; i < 0x40; i++) {
      cpu->spr_high[i] = get32(memory, offsetof(wii_cpu, spr_high) + i * 4u);
   }
}

/*
 * Emit the block at GUEST_ADDR and run it on @p side: the host interpreter
 * executes the code, the bridge runs the helpers against side->cpu. On
 * return side->cpu holds the guest state the block left in the mirror.
 */
static void
run_recompiled(exec_side *side, wii_recomp_emitter *emitter,
               const wii_recomp_ops *ops)
{
   uint32_t code[WII_RECOMP_MAX_CODE_WORDS];
   wii_recomp_block block;
   wii_cpu host;

   WII_CHECK(wii_recomp_discover(&side->memory, GUEST_ADDR, &block));
   wii_recomp_emitter_init(emitter, code, WII_ARRAY_SIZE(code));
   WII_CHECK(wii_recomp_emit_block(emitter, &block, ops));
   WII_CHECK(!emitter->overflow);
   for (size_t i = 0; i < emitter->count; i++) {
      WII_CHECK(wii_mem_write(&side->memory, CODE_ADDR + (uint32_t) i * 4u,
                              4, code[i]));
   }
   WII_CHECK(wii_mem_write(&side->memory, EXIT_ADDR, 4, 0x44000002u));
   WII_CHECK(wii_mem_zero(&side->memory, MIRROR_ADDR, sizeof(wii_cpu)));
   mirror_from_cpu(&side->memory, &side->cpu);

   wii_cpu_init(&host, &side->memory, CODE_ADDR);
   host.gpr[3] = MIRROR_ADDR;
   host.gpr[1] = STACK_ADDR;
   host.gpr[30] = SAVED_R30;
   for (unsigned r = 19; r < 30; r++) {
      host.gpr[r] = SAVED_CACHE + r;
   }
   host.lr = EXIT_ADDR;
   WII_CHECK(wii_mem_write(&side->memory, TABLE_ADDR + (0x80000000u >> 23) * 4u,
                           4, 0x40000000u));
   s_memory_calls = 0;
   s_execute_calls = 0;

   for (unsigned steps = 0; steps < 100000 && host.halt == WII_HALT_NONE;
        steps++) {
      if (host.pc == STUB_LOAD || host.pc == STUB_STORE ||
          host.pc == STUB_EXEC || host.pc == STUB_FP) {
         bool ok;

         cpu_from_mirror(&side->memory, &side->cpu);
         s_memory_calls += host.pc != STUB_EXEC;
         s_execute_calls += host.pc == STUB_EXEC;
         if (host.pc == STUB_LOAD) {
            ok = wii_recomp_load(&side->cpu, host.gpr[4], host.gpr[5],
                                 host.gpr[6] != 0, host.gpr[7]);
         } else if (host.pc == STUB_STORE) {
            ok = wii_recomp_store(&side->cpu, host.gpr[4], host.gpr[5],
                                  host.gpr[6]);
         } else if (host.pc == STUB_FP) {
            ok = wii_recomp_fp(&side->cpu, host.gpr[4], host.gpr[5],
                               host.gpr[6]);
         } else {
            ok = wii_recomp_execute(&side->cpu, host.gpr[4], host.gpr[5]);
         }
         mirror_from_cpu(&side->memory, &side->cpu);
         for (unsigned r = 4; r <= 12; r++) {
            host.gpr[r] = 0xDEAD0000u | r; /* volatile across a call */
         }
         host.gpr[3] = ok ? 1u : 0u;
         host.pc = host.lr;
         continue;
      }
      wii_cpu_step(&host);
   }
   WII_CHECK_U32((uint32_t) host.halt, (uint32_t) WII_HALT_SC);
   WII_CHECK_U32(host.gpr[1], STACK_ADDR);
   WII_CHECK_U32(host.gpr[30], SAVED_R30);
   for (unsigned r = 19; r < 30; r++) {
      WII_CHECK_U32(host.gpr[r], SAVED_CACHE + r);
   }
   cpu_from_mirror(&side->memory, &side->cpu);
}

/* Run the reference interpreter for @p steps instructions. */
static void
run_reference(exec_side *side, unsigned steps)
{
   for (unsigned i = 0; i < steps && side->cpu.halt == WII_HALT_NONE; i++) {
      wii_cpu_step(&side->cpu);
   }
}

static void
check_same(exec_side *ref, exec_side *rec)
{
   for (unsigned i = 0; i < 32; i++) {
      uint64_t a;
      uint64_t b;

      WII_CHECK_U32(rec->cpu.gpr[i], ref->cpu.gpr[i]);
      memcpy(&a, &ref->cpu.fpr[i], 8);
      memcpy(&b, &rec->cpu.fpr[i], 8);
      WII_CHECK(a == b);
      memcpy(&a, &ref->cpu.ps1[i], 8);
      memcpy(&b, &rec->cpu.ps1[i], 8);
      WII_CHECK(a == b);
   }
   for (size_t i = 0; i < WII_ARRAY_SIZE(k_scalars); i++) {
      if (k_scalars[i] == offsetof(wii_cpu, dec)) {
         continue; /* block-granular timing, by design */
      }
      WII_CHECK_U32(*scalar(&rec->cpu, k_scalars[i]),
                    *scalar(&ref->cpu, k_scalars[i]));
   }
   WII_CHECK(memcmp(ref->mem1 + (DATA_ADDR & 0x0FFFFFFFu),
                    rec->mem1 + (DATA_ADDR & 0x0FFFFFFFu), 0x1000) == 0);
}

/* Run @p program both ways; the reference executes @p steps instructions. */
static void
differential(const uint32_t *program, size_t count, setup_fn setup,
             unsigned steps, wii_recomp_emitter *emitter)
{
   const wii_recomp_ops *const ops[] = { &k_ps_ops, &k_ops, &k_fp_ops,
                                         &k_inline_ops };
   exec_side ref;

   side_init(&ref, program, count, setup);
   run_reference(&ref, steps);
   /* Plain code last, so the caller sees its emitter counts. */
   for (size_t o = WII_ARRAY_SIZE(k_optimise); o-- > 0;) {
      for (size_t i = 0; i < WII_ARRAY_SIZE(ops); i++) {
         exec_side rec;
         wii_recomp_ops with = *ops[i];

         with.optimise = k_optimise[o];
         side_init(&rec, program, count, setup);
         run_recompiled(&rec, emitter, &with);
         check_same(&ref, &rec);
         side_free(&rec);
      }
   }
   side_free(&ref);
}

static void
put_float(wii_memory *memory, uint32_t address, float value)
{
   uint32_t bits;
   memcpy(&bits, &value, sizeof(bits));
   WII_CHECK(wii_mem_write(memory, address, 4, bits));
}

static void
put_double_mem(wii_memory *memory, uint32_t address, double value)
{
   uint64_t bits;
   memcpy(&bits, &value, sizeof(bits));
   WII_CHECK(wii_mem_write(memory, address, 4, (uint32_t) (bits >> 32)));
   WII_CHECK(wii_mem_write(memory, address + 4, 4, (uint32_t) bits));
}

static void
setup_cr_ones(wii_cpu *cpu, wii_memory *memory)
{
   (void) memory;
   cpu->cr = 0xFFFFFFFFu;
   cpu->gpr[3] = 41;
}

/* Regression: CR logical operations sit mid-block and used to be dropped. */
WII_TEST(recomp_exec_crxor_mid_block_is_executed)
{
   const uint32_t program[] = {
      0x4CC63182u, /* crxor 6, 6, 6 (crclr 6) */
      0x38630001u, /* addi r3, r3, 1 */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_cr_ones, 3, &emitter);
   WII_CHECK_U32(emitter.helper_count, 1);
   WII_CHECK_U32(emitter.native_count, 2);
}

/* Without the interpreter helper a CR logical operation must be rejected,
 * not emitted as nothing. */
WII_TEST(recomp_emit_rejects_crxor_without_execute_helper)
{
   const uint32_t program[] = {
      0x38630001u, /* addi r3, r3, 1 */
      0x4CC63182u, /* crxor 6, 6, 6 */
      0x4E800020u, /* blr */
   };
   exec_side side;
   uint32_t code[WII_RECOMP_MAX_CODE_WORDS];
   wii_recomp_emitter emitter;
   wii_recomp_block block;

   side_init(&side, program, WII_ARRAY_SIZE(program), NULL);
   WII_CHECK(wii_recomp_discover(&side.memory, GUEST_ADDR, &block));
   wii_recomp_emitter_init(&emitter, code, WII_ARRAY_SIZE(code));
   WII_CHECK(!wii_recomp_emit_block(&emitter, &block, NULL));
   WII_CHECK_U32(emitter.failed_index, 1);
   WII_CHECK_U32((uint32_t) emitter.count, 0);
   side_free(&side);
}

static void
setup_float(wii_cpu *cpu, wii_memory *memory)
{
   cpu->gpr[4] = DATA_ADDR;
   cpu->gpr[7] = 0x30;
   cpu->fpscr = 0;
   put_float(memory, DATA_ADDR + 0x00, 1.5f);
   put_double_mem(memory, DATA_ADDR + 0x08, 1.0 / 3.0);
   put_float(memory, DATA_ADDR + 0x10, -2.25f);
   put_float(memory, DATA_ADDR + 0x14, 1.0e-3f);
}

WII_TEST(recomp_exec_scalar_float_block_matches_interpreter)
{
   const uint32_t program[] = {
      0xC0240000u, /* lfs f1, 0(r4) */
      0xC8440008u, /* lfd f2, 8(r4) */
      0xEC6208BAu, /* fmadds f3, f2, f2, f1 */
      0xFC81102Au, /* fadd f4, f1, f2 */
      0xFCA4182Eu, /* fsel f5, f4, f0, f3 */
      0xFCC0201Eu, /* fctiwz f6, f4 */
      0x7CC43FAEu, /* stfiwx f6, r4, r7 */
      0xD8640020u, /* stfd f3, 32(r4) */
      0xD0840028u, /* stfs f4, 40(r4) */
      0xFC811000u, /* fcmpu cr1, f1, f2 */
      0xFCE0048Eu, /* mffs f7 */
      0x41850008u, /* bgt cr1, +8 */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_float,
                WII_ARRAY_SIZE(program), &emitter);
   /* Only mffs has no native form. */
   WII_CHECK_U32(emitter.native_count, WII_ARRAY_SIZE(program) - 1u);
   WII_CHECK_U32(emitter.helper_count, 1);
}

static void
setup_paired(wii_cpu *cpu, wii_memory *memory)
{
   setup_float(cpu, memory);
   /* GQR0: float; GQR1: load and store as signed 16-bit, scale 2^-8. */
   cpu->spr_high[0] = 0;
   cpu->spr_high[1] = (8u << 24) | (7u << 16) | (8u << 8) | 7u;
   WII_CHECK(wii_mem_write(memory, DATA_ADDR + 0x30, 2, 0x0180u)); /* 1.5 */
   WII_CHECK(wii_mem_write(memory, DATA_ADDR + 0x32, 2, 0xFF00u)); /* -1.0 */
}

WII_TEST(recomp_exec_paired_single_block_matches_interpreter)
{
   const uint32_t program[] = {
      0xE0240010u, /* psq_l f1, 16(r4), 0, 0 (two floats) */
      0xE0441030u, /* psq_l f2, 48(r4), 0, 1 (two s16, scale 8) */
      0x106208FAu, /* ps_madd f3, f2, f3, f1 (f3 starts at 0) */
      0x1082082Au, /* ps_add f4, f2, f1 */
      0x10A414A0u, /* ps_merge10 f5, f4, f2 */
      0xF0A41040u, /* psq_st f5, 64(r4), 0, 1 */
      0xF0840048u, /* psq_st f4, 72(r4), 0, 0 */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_paired,
                WII_ARRAY_SIZE(program), &emitter);
   WII_CHECK_U32(emitter.helper_count, WII_ARRAY_SIZE(program) - 1u);
}

static void
setup_integer(wii_cpu *cpu, wii_memory *memory)
{
   (void) memory;
   cpu->gpr[3] = 0x7FFFFFFFu;
   cpu->gpr[4] = 1;
   cpu->gpr[5] = 0x00F00000u;
   cpu->gpr[6] = DATA_ADDR;
   cpu->ctr = 0x80004000u;
   cpu->xer = 0;
}

WII_TEST(recomp_exec_record_forms_spr_and_bctr_match_interpreter)
{
   const uint32_t program[] = {
      0x7C632215u, /* add. r3, r3, r4 (overflows to negative) */
      0x7CE32014u, /* addc r7, r3, r4 */
      0x7D032114u, /* adde r8, r3, r4 */
      0x7CA90034u, /* cntlzw r9, r5 */
      0x54AA063Fu, /* rlwinm. r10, r5, 0, 24, 31 */
      0x7D6802A6u, /* mflr r11 */
      0x91660000u, /* stw r11, 0(r6) */
      0x95860008u, /* stwu r12, 8(r6) */
      0x81860000u, /* lwz r12, 0(r6) */
      0x4E800420u, /* bctr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_integer,
                WII_ARRAY_SIZE(program), &emitter);
}

static void
setup_fault(wii_cpu *cpu, wii_memory *memory)
{
   setup_float(cpu, memory);
   wii_cpu_set_guest_mode(cpu, true);
   cpu->gpr[5] = 0x81000000u; /* past the end of MEM1 */
}

/* A fault in an interpreter call leaves the block at the exception vector
 * with the precise SRR0, and the instructions after it do not run. */
WII_TEST(recomp_exec_fault_in_helper_exits_precisely)
{
   const uint32_t program[] = {
      0x38600001u, /* li r3, 1 */
      0xC0250000u, /* lfs f1, 0(r5) -> DSI */
      0x38600002u, /* li r3, 2 */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_fault, 2, &emitter);
}

static void
setup_sc(wii_cpu *cpu, wii_memory *memory)
{
   (void) memory;
   wii_cpu_set_guest_mode(cpu, true);
   cpu->gpr[3] = 5;
}

/* sc ends the block and leaves through the system-call vector. */
WII_TEST(recomp_exec_sc_ends_block_at_vector)
{
   const uint32_t program[] = {
      0x38630001u, /* addi r3, r3, 1 */
      0x44000002u, /* sc */
      0x38630001u, /* addi r3, r3, 1 (next block) */
   };
   exec_side side;
   wii_recomp_block block;
   wii_recomp_emitter emitter;

   side_init(&side, program, WII_ARRAY_SIZE(program), setup_sc);
   WII_CHECK(wii_recomp_discover(&side.memory, GUEST_ADDR, &block));
   WII_CHECK_U32(block.count, 2);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_SYSTEM);
   side_free(&side);

   differential(program, WII_ARRAY_SIZE(program), setup_sc, 2, &emitter);
}

/* The integer memory helpers, end to end. */
WII_TEST(recomp_exec_memory_helpers_match_interpreter)
{
   const uint32_t program[] = {
      0x3D008000u, /* lis r8, 0x8000 */
      0x61088000u, /* ori r8, r8, 0x8000 (DATA_ADDR) */
      0x38E0007Bu, /* li r7, 123 */
      0x90E80004u, /* stw r7, 4(r8) */
      0x95280010u, /* stwu r9, 16(r8) */
      0x8068FFF4u, /* lwz r3, -12(r8) */
      0xA8880000u, /* lha r4, 0(r8) */
      0x48000010u, /* b +16 */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_integer,
                WII_ARRAY_SIZE(program), &emitter);
   WII_CHECK_U32(emitter.helper_count, 0);
}

/* A native-only emitter reports where it stopped, so the dispatcher can
 * emit the prefix. */
WII_TEST(recomp_emit_reports_failed_index_for_float)
{
   const uint32_t program[] = {
      0x38630001u, /* addi r3, r3, 1 */
      0x38630001u, /* addi r3, r3, 1 */
      0xFC22182Au, /* fadd f1, f2, f3 */
      0x4E800020u, /* blr */
   };
   exec_side side;
   uint32_t code[WII_RECOMP_MAX_CODE_WORDS];
   wii_recomp_emitter emitter;
   wii_recomp_block block;

   side_init(&side, program, WII_ARRAY_SIZE(program), NULL);
   WII_CHECK(wii_recomp_discover(&side.memory, GUEST_ADDR, &block));
   WII_CHECK_U32(block.count, 4);
   wii_recomp_emitter_init(&emitter, code, WII_ARRAY_SIZE(code));
   WII_CHECK(!wii_recomp_emit_block(&emitter, &block, NULL));
   WII_CHECK_U32(emitter.failed_index, 2);
   side_free(&side);
}

WII_TEST(recomp_is_native_reports_emitter_coverage)
{
   WII_CHECK(wii_recomp_is_native(0x38630001u));  /* addi */
   WII_CHECK(wii_recomp_is_native(0x80640000u));  /* lwz */
   WII_CHECK(wii_recomp_is_native(0x4E800020u));  /* blr */
   WII_CHECK(wii_recomp_is_native(0xFC22182Au));  /* fadd */
   WII_CHECK(!wii_recomp_is_native(0xFC22182Bu)); /* fadd. */
   WII_CHECK(!wii_recomp_is_native(0xEC201830u)); /* fres */
   WII_CHECK(wii_recomp_is_native(0x7C632215u));  /* add. */
   WII_CHECK(wii_recomp_is_native(0x7C0803A6u));  /* mtlr r0 */
   WII_CHECK(wii_recomp_is_native(0x7CE32014u));  /* addc */
   WII_CHECK(wii_recomp_is_native(0x7D032114u));  /* adde */
   WII_CHECK(!wii_recomp_is_native(0x7C70E3A6u)); /* mtspr GQR0 */
   WII_CHECK(wii_recomp_is_native(0x7C0323ACu));  /* dcbi r3, r4 */
   WII_CHECK(wii_recomp_is_native(0x7C0004ACu));  /* sync */
   WII_CHECK(wii_recomp_is_native(0x4C00012Cu));  /* isync */
   WII_CHECK(!wii_recomp_is_native(0x7C0320ACu)); /* dcbf r3, r4: marks a page */
   WII_CHECK(!wii_recomp_is_native(0x7C001FACu)); /* icbi 0, r3 */
   WII_CHECK(!wii_recomp_is_native(0x4CC63182u)); /* crxor */
   WII_CHECK(wii_recomp_is_native(0x4E800420u));  /* bctr */
   WII_CHECK(wii_recomp_is_native(0x4E800421u));  /* bctrl */
   WII_CHECK(wii_recomp_is_native(0x4D820020u));  /* beqlr */
   WII_CHECK(!wii_recomp_is_native(0x4E000420u)); /* bcctr counting CTR */
   WII_CHECK(wii_recomp_is_native(0xC0240000u));  /* lfs f1, 0(r4) */
   WII_CHECK(wii_recomp_is_native(0xD4260004u));  /* stfsu f1, 4(r6) */
   WII_CHECK(wii_recomp_is_native(0x7CA544EEu));  /* lfdux f5, r5, r8 */
   WII_CHECK(wii_recomp_is_native(0x20830000u));  /* subfic r4, r3, 0 */
   WII_CHECK(!wii_recomp_is_native(0xC4200004u)); /* lfsu f1, 4(0): invalid */
   WII_CHECK(wii_recomp_is_native(0x7CC43FAEu));  /* stfiwx */
}

static void
setup_srawi(wii_cpu *cpu, wii_memory *memory)
{
   (void) memory;
   cpu->gpr[3] = 0xFFFFFFF1u; /* negative, with one bits shifted out */
   cpu->gpr[5] = 0x00000010u; /* positive */
   cpu->xer = 0;
}

/* Regression: srawi sets XER[CA] when a negative value loses one bits. The
 * native form must update the guest XER, not only the host's. */
WII_TEST(recomp_exec_srawi_sets_guest_carry)
{
   const uint32_t program[] = {
      0x7C640E70u, /* srawi r4, r3, 1 */
      0x4E800020u, /* blr */
   };
   const uint32_t clears[] = {
      0x7C640E70u, /* srawi r4, r3, 1 (sets CA) */
      0x7CA60E70u, /* srawi r6, r5, 1 (clears CA) */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_srawi,
                WII_ARRAY_SIZE(program), &emitter);
   differential(clears, WII_ARRAY_SIZE(clears), setup_srawi,
                WII_ARRAY_SIZE(clears), &emitter);
}

static void
setup_record(wii_cpu *cpu, wii_memory *memory)
{
   (void) memory;
   cpu->gpr[3] = 0x7FFFFFFFu;
   cpu->gpr[4] = 1;
   cpu->gpr[5] = 0x00F000F0u;
   cpu->gpr[7] = 0x80004321u;
   cpu->ctr = 0x12345678u;
   cpu->lr = 0x80005000u;
   cpu->xer = 0x80000000u; /* SO set: every record form must copy it */
   cpu->cr = 0x0F0F0F0Fu;
}

WII_TEST(recomp_exec_native_record_forms_and_spr_moves)
{
   const uint32_t program[] = {
      0x7C632215u, /* add. r3, r3, r4 (negative) */
      0x7CA62B79u, /* or. r6, r5, r5 */
      0x70A8000Fu, /* andi. r8, r5, 0x000F */
      0x74A900F0u, /* andis. r9, r5, 0x00F0 */
      0x54AA063Fu, /* rlwinm. r10, r5, 0, 24, 31 */
      0x7CEB0E71u, /* srawi. r11, r7, 1 */
      0x7D8400D1u, /* neg. r12, r4 */
      0x7D8903A6u, /* mtctr r12 */
      0x7DA802A6u, /* mflr r13 */
      0x7DC902A6u, /* mfctr r14 */
      0x7C8803A6u, /* mtlr r4 */
      0x7DE102A6u, /* mfxer r15 */
      0x48000010u, /* b +16 */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_record,
                WII_ARRAY_SIZE(program), &emitter);
   WII_CHECK_U32(emitter.helper_count, 0);
   WII_CHECK_U32(emitter.native_count, WII_ARRAY_SIZE(program));
}

static void
setup_fp_memory(wii_cpu *cpu, wii_memory *memory)
{
   cpu->gpr[4] = DATA_ADDR;
   cpu->gpr[5] = DATA_ADDR + 0x100u;
   cpu->gpr[6] = DATA_ADDR + 0x200u;
   cpu->gpr[7] = 0x10;
   cpu->gpr[8] = 8;
   cpu->gpr[9] = 0x20;
   cpu->fpr[1] = 7.0;
   cpu->ps1[1] = -7.0;
   put_float(memory, DATA_ADDR + 0x00, 1.5f);
   put_float(memory, DATA_ADDR + 0x04, -2.25f);
   put_float(memory, DATA_ADDR + 0x14, 3.1f);
   put_double_mem(memory, DATA_ADDR + 0x108, 1.0 / 3.0);
   put_double_mem(memory, DATA_ADDR + 0x110, 1.0e300); /* overflows a single */
}

/* Every FP load/store addressing form runs natively, with the interpreter's
 * conversions: lfs fills both paired-single slots, stfs rounds (1e300 to
 * infinity), and the update forms write RA. */
WII_TEST(recomp_exec_fp_loads_and_stores_match_interpreter)
{
   const uint32_t program[] = {
      0xC0240000u, /* lfs f1, 0(r4) */
      0xC4440004u, /* lfsu f2, 4(r4) */
      0xCC650008u, /* lfdu f3, 8(r5) */
      0x7C843C2Eu, /* lfsx f4, r4, r7 */
      0x7CA544EEu, /* lfdux f5, r5, r8 */
      0xD4260004u, /* stfsu f1, 4(r6) */
      0xDC660008u, /* stfdu f3, 8(r6) */
      0x7C46452Eu, /* stfsx f2, r6, r8 */
      0x7CA63DAEu, /* stfdx f5, r6, r7 */
      0x7CA64D6Eu, /* stfsux f5, r6, r9 */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_fp_memory,
                WII_ARRAY_SIZE(program), &emitter);
   WII_CHECK_U32(emitter.helper_count, 0);
   WII_CHECK_U32(emitter.native_count, WII_ARRAY_SIZE(program));
}

static void
setup_fp_fault(wii_cpu *cpu, wii_memory *memory)
{
   setup_fp_memory(cpu, memory);
   wii_cpu_set_guest_mode(cpu, true);
   cpu->gpr[6] = 0x81000000u; /* past the end of MEM1 */
}

/* A faulting update-form store leaves RA unchanged and exits precisely. */
WII_TEST(recomp_exec_fp_store_fault_skips_update)
{
   const uint32_t program[] = {
      0xC0240000u, /* lfs f1, 0(r4) */
      0xD4260004u, /* stfsu f1, 4(r6) -> DSI */
      0x38600002u, /* li r3, 2 */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_fp_fault, 2,
                &emitter);
}

static void
setup_subfic(wii_cpu *cpu, wii_memory *memory)
{
   (void) memory;
   cpu->gpr[3] = 0;
   cpu->gpr[5] = 10;
   cpu->xer = 0;
}

static void
setup_subfic_carry(wii_cpu *cpu, wii_memory *memory)
{
   setup_subfic(cpu, memory);
   cpu->xer = 0x20000000u; /* CA set, so a clearing subfic must clear it */
}

/* subfic sets XER[CA]; adde reads it back through the interpreter call. */
WII_TEST(recomp_exec_subfic_sets_guest_carry)
{
   const uint32_t sets[] = {
      0x20C50005u, /* subfic r6, r5, 5 (5 - 10: CA clear) */
      0x7D031914u, /* adde r8, r3, r3 */
      0x20830000u, /* subfic r4, r3, 0 (0 - 0: CA set) */
      0x4E800020u, /* blr */
   };
   const uint32_t clears[] = {
      0x20E5FFFFu, /* subfic r7, r5, -1 (CA set) */
      0x7D031914u, /* adde r8, r3, r3 */
      0x20C50005u, /* subfic r6, r5, 5 (CA clear) */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(sets, WII_ARRAY_SIZE(sets), setup_subfic,
                WII_ARRAY_SIZE(sets), &emitter);
   WII_CHECK_U32(emitter.native_count, 4);
   differential(clears, WII_ARRAY_SIZE(clears), setup_subfic_carry,
                WII_ARRAY_SIZE(clears), &emitter);
   WII_CHECK_U32(emitter.native_count, 4);
}

/* --- Block chaining --- */

#define CODE_B_ADDR   0x80014000u
#define COUNTERS_ADDR 0x80009000u /* a negative low half */
#define JUMPS_ADDR    0x80098000u /* also negative */

/* Emit the block at guest @p pc to @p code_addr and return its emitter. */
static void
emit_at(exec_side *side, uint32_t pc, uint32_t code_addr, uint32_t counter,
        wii_recomp_emitter *emitter)
{
   uint32_t code[WII_RECOMP_MAX_CODE_WORDS];
   wii_recomp_block block;

   WII_CHECK(wii_recomp_discover(&side->memory, pc, &block));
   wii_recomp_emitter_init(emitter, code, WII_ARRAY_SIZE(code));
   emitter->run_counter = counter;
   wii_recomp_ops ops = k_ops;
   ops.optimise = s_optimise;
   ops.jump_table = JUMPS_ADDR;
   WII_CHECK(wii_recomp_emit_block(emitter, &block, &ops));
   for (size_t i = 0; i < emitter->count; i++) {
      WII_CHECK(wii_mem_write(&side->memory, code_addr + (uint32_t) i * 4u,
                              4, code[i]));
   }
}

/* Link every exit of the block at @p code_addr whose target is @p target_pc
 * to the block at @p target_code. */
static void
link_exits(exec_side *side, const wii_recomp_emitter *emitter,
           uint32_t code_addr, uint32_t target_pc,
           const wii_recomp_emitter *target, uint32_t target_code)
{
   for (unsigned i = 0; i < emitter->exit_count; i++) {
      const uint32_t slot = code_addr + (uint32_t) emitter->exits[i].index * 4u;
      uint32_t word = 0;

      if (emitter->exits[i].target != target_pc) {
         continue;
      }
      WII_CHECK(wii_recomp_link_word(
         slot, target_code + (uint32_t) target->chain_entry * 4u, &word));
      WII_CHECK(wii_mem_write(&side->memory, slot, 4, word));
   }
}

/* Run the code at @p entry with @p budget; return the budget left. */
static int32_t
run_chained(exec_side *side, uint32_t entry, int32_t budget)
{
   wii_cpu host;

   WII_CHECK(wii_mem_write(&side->memory, EXIT_ADDR, 4, 0x44000002u));
   WII_CHECK(wii_mem_zero(&side->memory, MIRROR_ADDR, sizeof(wii_cpu)));
   mirror_from_cpu(&side->memory, &side->cpu);
   put32(&side->memory, offsetof(wii_cpu, recomp_budget), (uint32_t) budget);

   wii_cpu_init(&host, &side->memory, entry);
   host.gpr[3] = MIRROR_ADDR;
   host.gpr[1] = STACK_ADDR;
   host.lr = EXIT_ADDR;
   for (unsigned r = 19; r < 31; r++) {
      host.gpr[r] = SAVED_CACHE + r;
   }
   for (unsigned steps = 0; steps < 100000 && host.halt == WII_HALT_NONE;
        steps++) {
      WII_CHECK(host.pc != STUB_LOAD && host.pc != STUB_STORE &&
                host.pc != STUB_EXEC && host.pc != STUB_FP);
      wii_cpu_step(&host);
   }
   WII_CHECK_U32((uint32_t) host.halt, (uint32_t) WII_HALT_SC);
   WII_CHECK_U32(host.gpr[1], STACK_ADDR);
   for (unsigned r = 19; r < 31; r++) {
      WII_CHECK_U32(host.gpr[r], SAVED_CACHE + r);
   }
   cpu_from_mirror(&side->memory, &side->cpu);
   return (int32_t) get32(&side->memory, offsetof(wii_cpu, recomp_budget));
}

/*
 * The counters' address has the top bit of its low half set, which the
 * shorter counter update must allow for.
 */
static void
setup_loop(wii_cpu *cpu, wii_memory *memory)
{
   (void) memory;
   cpu->gpr[3] = 100;
   cpu->gpr[4] = 200;
   cpu->ctr = 5;
}

static uint32_t
read_counter(exec_side *side, unsigned index)
{
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&side->memory, COUNTERS_ADDR + index * 4u, 4,
                          &value));
   return value;
}

/*
 * A two-block loop, linked: block A (addi, bdnz A) chains to itself and then
 * to block B (addi, blr). With @p budget instructions the chain must stop
 * where the interpreter is after the same number of instructions.
 */
static void
check_chained_loop(int32_t budget, unsigned expected_steps,
                   uint32_t expected_runs_a, uint32_t expected_runs_b)
{
   const uint32_t program[] = {
      0x38630001u, /* addi r3, r3, 1 */
      0x4200FFFCu, /* bdnz -4 */
      0x38840001u, /* addi r4, r4, 1 */
      0x4E800020u, /* blr */
   };
   exec_side ref;
   exec_side rec;
   wii_recomp_emitter block_a;
   wii_recomp_emitter block_b;
   int32_t left;

   side_init(&ref, program, WII_ARRAY_SIZE(program), setup_loop);
   side_init(&rec, program, WII_ARRAY_SIZE(program), setup_loop);
   emit_at(&rec, GUEST_ADDR, CODE_ADDR, COUNTERS_ADDR, &block_a);
   emit_at(&rec, GUEST_ADDR + 8u, CODE_B_ADDR, COUNTERS_ADDR + 4u, &block_b);
   WII_CHECK_U32(block_a.exit_count, 2);
   WII_CHECK_U32(block_b.exit_count, 0); /* blr returns */
   link_exits(&rec, &block_a, CODE_ADDR, GUEST_ADDR, &block_a, CODE_ADDR);
   link_exits(&rec, &block_a, CODE_ADDR, GUEST_ADDR + 8u, &block_b,
              CODE_B_ADDR);

   left = run_chained(&rec, CODE_ADDR, budget);
   run_reference(&ref, expected_steps);
   /* Instructions run, as the dispatcher counts them. */
   WII_CHECK_U32((uint32_t) (budget - left), expected_steps);
   check_same(&ref, &rec);
   WII_CHECK_U32(read_counter(&rec, 0), expected_runs_a);
   WII_CHECK_U32(read_counter(&rec, 1), expected_runs_b);
   side_free(&ref);
   side_free(&rec);
}

WII_TEST(recomp_exec_chained_loop_runs_to_completion)
{
   /* Five loop iterations, then block B: 12 instructions, all chained. */
   for (size_t o = 0; o < WII_ARRAY_SIZE(k_optimise); o++) {
      s_optimise = k_optimise[o];
      check_chained_loop(100, 12, 5, 1);
   }
   s_optimise = 0;
}

WII_TEST(recomp_exec_chain_stops_when_budget_runs_out)
{
   /* Budget 5: A runs at 5, 3 and 1, leaving -1; the third run's exit
    * returns to the dispatcher at A with two iterations still to go. */
   for (size_t o = 0; o < WII_ARRAY_SIZE(k_optimise); o++) {
      s_optimise = k_optimise[o];
      check_chained_loop(5, 6, 3, 0);
   }
   s_optimise = 0;
}

WII_TEST(recomp_exec_unlinked_exit_returns_with_target_pc)
{
   const uint32_t program[] = {
      0x38630001u, /* addi r3, r3, 1 */
      0x48000008u, /* b +8 */
   };
   exec_side ref;
   exec_side rec;
   wii_recomp_emitter emitter;
   int32_t left;

   for (size_t o = 0; o < WII_ARRAY_SIZE(k_optimise); o++) {
      s_optimise = k_optimise[o];
      side_init(&ref, program, WII_ARRAY_SIZE(program), setup_loop);
      side_init(&rec, program, WII_ARRAY_SIZE(program), setup_loop);
      emit_at(&rec, GUEST_ADDR, CODE_ADDR, 0, &emitter);
      left = run_chained(&rec, CODE_ADDR, 1000);
      run_reference(&ref, 2);
      WII_CHECK_U32((uint32_t) (1000 - left), 2);
      check_same(&ref, &rec);
      WII_CHECK_U32(rec.cpu.pc, GUEST_ADDR + 12u);
      side_free(&ref);
      side_free(&rec);
   }
   s_optimise = 0;
}

WII_TEST(recomp_link_word_encodes_branch_and_checks_range)
{
   uint32_t word = 0;

   WII_CHECK(wii_recomp_link_word(0x01800100u, 0x01800014u, &word));
   WII_CHECK_U32(word, 0x4BFFFF14u); /* b -0xEC */
   WII_CHECK(wii_recomp_link_word(0x01800000u, 0x01900000u, &word));
   WII_CHECK_U32(word, 0x48100000u);
   WII_CHECK(!wii_recomp_link_word(0x01800000u, 0x03800000u, &word));
   WII_CHECK(!wii_recomp_link_word(0x01800000u, 0x01800002u, &word));
}

/* Pairs of operands at the edges of sign, carry and shift counts. */
static unsigned s_edge;

static void
setup_edges(wii_cpu *cpu, wii_memory *memory)
{
   static const uint32_t edges[][4] = {
      { 0x7FFFFFFFu, 0x80000000u, 1u, 32u },
      { 0xFFFF8080u, 0x00007F7Fu, 31u, 0u },
      { 0x00000000u, 0xFFFFFFFFu, 0u, 63u },
      { 0x80000001u, 0x80000001u, 4u, 31u },
      { 0x12345678u, 0x9ABCDEF0u, 0xFFu, 40u },
      { 0xFFFFFFFFu, 0x00000001u, 33u, 5u },
   };
   (void) memory;
   for (unsigned i = 0; i < 4u; i++) {
      cpu->gpr[3u + i] = edges[s_edge][i];
   }
   cpu->gpr[0] = 0;
   cpu->gpr[19] = 0x5A5AA5A5u;
   /* SO set, and CA the opposite of the last case. */
   cpu->xer = 0x80000000u | ((s_edge & 1u) << 29);
}

#define EDGES 6u

WII_TEST(recomp_exec_native_integer_forms_match_interpreter)
{
   const uint32_t plain[] = {
      0x7D032096u, /* mulhw r8, r3, r4 */
      0x7D232097u, /* mulhw. r9, r3, r4 */
      0x7D432016u, /* mulhwu r10, r3, r4 */
      0x7D632017u, /* mulhwu. r11, r3, r4 */
      0x7C6C2079u, /* andc. r12, r3, r4 */
      0x7C6D2338u, /* orc r13, r3, r4 */
      0x7C6E23B8u, /* nand r14, r3, r4 */
      0x7C6F2238u, /* eqv r15, r3, r4 */
      0x7C700735u, /* extsh. r16, r3 */
      0x7C710774u, /* extsb r17, r3 */
      0x7CB20034u, /* cntlzw r18, r5 */
      0x50644126u, /* rlwimi r4, r3, 8, 4, 19 */
      0x5093E787u, /* rlwimi. r19, r4, 28, 30, 3 */
      0x5C7428F9u, /* rlwnm. r20, r3, r5, 3, 28 */
      0x4E800020u, /* blr */
   };
   const uint32_t carries[] = {
      0x7C682E30u, /* sraw r8, r3, r5 */
      0x7D200114u, /* adde r9, r0, r0 (reads CA) */
      0x7C6A3631u, /* sraw. r10, r3, r6 */
      0x7D600114u, /* adde r11, r0, r0 */
      0x31830001u, /* addic r12, r3, 1 */
      0x7DA00114u, /* adde r13, r0, r0 */
      0x35C3FFFFu, /* addic. r14, r3, -1 */
      0x7DE00114u, /* adde r15, r0, r0 */
      0x7E032015u, /* addc. r16, r3, r4 */
      0x7E200114u, /* adde r17, r0, r0 */
      0x7E432010u, /* subfc r18, r3, r4 */
      0x7E600114u, /* adde r19, r0, r0 */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   for (s_edge = 0; s_edge < EDGES; s_edge++) {
      differential(plain, WII_ARRAY_SIZE(plain), setup_edges, WII_ARRAY_SIZE(plain), &emitter);
      WII_CHECK_U32(emitter.helper_count, 0);
      differential(carries, WII_ARRAY_SIZE(carries), setup_edges, WII_ARRAY_SIZE(carries),
                   &emitter);
      WII_CHECK_U32(emitter.helper_count, 0);
   }
}

/* The forms that add the carry in, with CA clear and set, plain and record;
 * each reads the CA the one before it left. rD is also a source. */
WII_TEST(recomp_exec_extended_arithmetic_matches_interpreter)
{
   static const unsigned xo[] = { 138, 136, 202, 234, 200, 232 };
   wii_recomp_emitter emitter;

   for (size_t i = 0; i < WII_ARRAY_SIZE(xo); i++) {
      for (uint32_t rc = 0; rc < 2; rc++) {
         /* adde and subfe take rB; the others have none. */
         const uint32_t rb = i < 2 ? 4u : 0u;
         const uint32_t base = 0x7C000000u | (rb << 11) | (xo[i] << 1) | rc;
         const uint32_t program[] = {
            base | (8u << 21) | (3u << 16),
            base | (9u << 21) | (5u << 16),
            base | (10u << 21) | (6u << 16),
            base | (3u << 21) | (3u << 16),
            base | (4u << 21) | (4u << 16),
            0x7D6102A6u, /* mfxer r11 */
         };

         for (s_edge = 0; s_edge < EDGES; s_edge++) {
            differential(program, WII_ARRAY_SIZE(program), setup_edges,
                         WII_ARRAY_SIZE(program), &emitter);
            WII_CHECK_U32(emitter.helper_count, 0);
         }
      }
   }
}

static void
setup_update(wii_cpu *cpu, wii_memory *memory)
{
   for (uint32_t i = 0; i < 64u; i += 4u) {
      wii_mem_write(memory, DATA_ADDR + i, 4, 0x81F2E3D4u + i * 0x01010101u);
   }
   cpu->gpr[3] = 0xCAFEBABEu;
   cpu->gpr[6] = DATA_ADDR;
   cpu->gpr[7] = 4u;
}

/* The indexed update forms used to end the block and run interpreted. */
WII_TEST(recomp_exec_indexed_update_forms_match_interpreter)
{
   const uint32_t program[] = {
      0x7D06386Eu, /* lwzux r8, r6, r7 */
      0x7D2638EEu, /* lbzux r9, r6, r7 */
      0x7D463A6Eu, /* lhzux r10, r6, r7 */
      0x7D663AEEu, /* lhaux r11, r6, r7 */
      0x7C6639EEu, /* stbux r3, r6, r7 */
      0x7C663B6Eu, /* sthux r3, r6, r7 */
      0x7D80302Eu, /* lwzx r12, 0, r6 */
      0x4E800020u, /* blr */
   };
   const uint32_t own_index[] = {
      0x7CE6386Eu, /* lwzux r7, r6, r7 (loads its own index) */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_update, WII_ARRAY_SIZE(program),
                &emitter);
   WII_CHECK_U32(emitter.helper_count, 0);
   /* The new base must come from the index before the load replaced it. */
   differential(own_index, WII_ARRAY_SIZE(own_index), setup_update, WII_ARRAY_SIZE(own_index),
                &emitter);
   WII_CHECK_U32(emitter.helper_count, 0);
}

static unsigned s_own_index;

static void
setup_own_index(wii_cpu *cpu, wii_memory *memory)
{
   /* In RAM; unaligned, which leaves the inline path; and past the end of
    * MEM1, which faults and changes neither register. */
   static const uint32_t index[] = { 4u, 5u, 0x02000000u };

   setup_update(cpu, memory);
   wii_cpu_set_guest_mode(cpu, true);
   cpu->gpr[7] = index[s_own_index];
}

/* A loop over 16-bit samples compiles to `lhaux rX, rBase, rX`. The registers
 * are read again after it, from the cache and from the context. */
WII_TEST(recomp_exec_load_into_its_own_index_matches_interpreter)
{
   static const unsigned xo[] = { 55, 119, 311, 375 }; /* l[wbh]zux, lhaux */
   wii_recomp_emitter emitter;

   for (size_t i = 0; i < WII_ARRAY_SIZE(xo); i++) {
      for (unsigned cached = 0; cached < 2; cached++) {
         const uint32_t program[] = {
            cached ? 0x7D063A14u : 0x60000000u, /* add r8, r6, r7; nop */
            0x7CE63800u | (xo[i] << 1),         /* l..ux r7, r6, r7 */
            0x7D263A14u,                        /* add r9, r6, r7 */
            0x38E70001u,                        /* addi r7, r7, 1 */
         };

         for (s_own_index = 0; s_own_index < 3; s_own_index++) {
            differential(program, WII_ARRAY_SIZE(program), setup_own_index,
                         s_own_index == 2 ? 2 : WII_ARRAY_SIZE(program),
                         &emitter);
            WII_CHECK_U32(emitter.helper_count, 0);
         }
      }
   }
}

static void
setup_inline(wii_cpu *cpu, wii_memory *memory)
{
   setup_fp_memory(cpu, memory);
   for (uint32_t i = 0; i < 64; i += 4) {
      WII_CHECK(wii_mem_write(memory, DATA_ADDR + 0x800u + i, 4,
                              0x81F27384u + i * 0x01030507u));
   }
   cpu->gpr[3] = 0x89ABCDEFu;
   cpu->gpr[20] = DATA_ADDR + 0x800u;
   cpu->gpr[21] = DATA_ADDR + 0x900u;
}

/* Aligned accesses to RAM must not leave the block. */
WII_TEST(recomp_exec_aligned_ram_accesses_run_inline)
{
   const uint32_t program[] = {
      0x81140004u, /* lwz r8, 4(r20) */
      0x89340007u, /* lbz r9, 7(r20) */
      0xA154000Au, /* lhz r10, 10(r20) */
      0xA974000Cu, /* lha r11, 12(r20) */
      0x85940010u, /* lwzu r12, 16(r20) */
      0x90750000u, /* stw r3, 0(r21) */
      0x98750005u, /* stb r3, 5(r21) */
      0xB0750006u, /* sth r3, 6(r21) */
      0x94750008u, /* stwu r3, 8(r21) */
      0x82940000u, /* lwz r20, 0(r20) (its own base) */
      0xC0240000u, /* lfs f1, 0(r4) */
      0xD0350008u, /* stfs f1, 8(r21) */
      0xC8650008u, /* lfd f3, 8(r5) */
      0xD8750010u, /* stfd f3, 16(r21) */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_inline,
                WII_ARRAY_SIZE(program), &emitter);
   WII_CHECK_U32(emitter.helper_count, 0);
   WII_CHECK_U32(s_memory_calls, 0);
}

/* Unaligned accesses and unmapped pages take the helper and come back. */
WII_TEST(recomp_exec_other_accesses_call_the_helper)
{
   const uint32_t program[] = {
      0x81140002u, /* lwz r8, 2(r20) */
      0xA1540001u, /* lhz r10, 1(r20) */
      0x90750003u, /* stw r3, 3(r21) */
      0xC8740004u, /* lfd f3, 4(r20) (word aligned only) */
      0x85940001u, /* lwzu r12, 1(r20) */
      0x81607000u, /* lwz r11, 0x7000(0) (physical address) */
      0x82B50004u, /* lwz r21, 4(r21) (inline again) */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_inline,
                WII_ARRAY_SIZE(program), &emitter);
   WII_CHECK_U32(emitter.helper_count, 0);
   WII_CHECK_U32(s_memory_calls, 6);
}

/* The longest block with the longest accesses fits, and its branches reach. */
WII_TEST(recomp_exec_full_block_of_update_accesses)
{
   uint32_t program[WII_RECOMP_MAX_BLOCK];
   wii_recomp_emitter emitter;

   for (unsigned i = 0; i < WII_RECOMP_MAX_BLOCK - 1u; i++) {
      program[i] = (i & 1u) ? 0x7C3444EEu  /* lfdux f1, r20, r8 */
                            : 0x7C35456Eu; /* stfsux f1, r21, r8 */
   }
   program[WII_RECOMP_MAX_BLOCK - 1u] = 0x4E800020u;
   differential(program, WII_ARRAY_SIZE(program), setup_inline,
                WII_ARRAY_SIZE(program), &emitter);
   WII_CHECK_U32(emitter.helper_count, 0);
}

static void
setup_fp_arithmetic(wii_cpu *cpu, wii_memory *memory)
{
   static const double values[] = {
      1.0 / 3.0, -2.5, 1.0e300, -0.0, 1.0e-310, 3.0e9, -7.75, 0.1f,
   };
   setup_fp_memory(cpu, memory);
   for (unsigned i = 0; i < 8; i++) {
      cpu->fpr[i] = values[i];
      cpu->ps1[i] = 100.0 + i;
   }
   cpu->xer = 0x80000000u;
   cpu->fpscr = 0x00000004u; /* NI */
}

static void
setup_fp_nan(wii_cpu *cpu, wii_memory *memory)
{
   setup_fp_arithmetic(cpu, memory);
   cpu->fpr[1] = (double) NAN;
   cpu->fpr[2] = (double) INFINITY;
   cpu->fpr[6] = (double) -INFINITY;
}

/* Every native form, results, both slots, CR and FPSCR. */
WII_TEST(recomp_exec_native_fp_arithmetic_matches_interpreter)
{
   const uint32_t program[] = {
      0xED00382Au, /* fadds f8, f0, f7 */
      0xED213828u, /* fsubs f9, f1, f7 */
      0xED4001F2u, /* fmuls f10, f0, f7 */
      0xED613824u, /* fdivs f11, f1, f7 */
      0xED8109FAu, /* fmadds f12, f1, f7, f1 */
      0xEDA109F8u, /* fmsubs f13, f1, f7, f1 */
      0xEDC109FCu, /* fnmsubs f14, f1, f7, f1 */
      0xEDE109FEu, /* fnmadds f15, f1, f7, f1 */
      0xFE00382Au, /* fadd f16, f0, f7 */
      0xFE263028u, /* fsub f17, f6, f6 */
      0xFE4201B2u, /* fmul f18, f2, f6 */
      0xFE662024u, /* fdiv f19, f6, f4 */
      0xFE8009FAu, /* fmadd f20, f0, f7, f1 */
      0xFEA631EEu, /* fsel f21, f6, f7, f6 */
      0xFEC01018u, /* frsp f22, f2 (overflows) */
      0xFEE0281Eu, /* fctiwz f23, f5 (saturates) */
      0xFF00301Cu, /* fctiw f24, f6 */
      0xFF200890u, /* fmr f25, f1 */
      0xFF400850u, /* fneg f26, f1 */
      0xFF601A10u, /* fabs f27, f3 */
      0xFF800110u, /* fnabs f28, f0 */
      0xFD813000u, /* fcmpu cr3, f1, f6 */
      0xFF033840u, /* fcmpo cr6, f3, f7 */
      0x7EE02FAEu, /* stfiwx f23, 0, r5 */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_fp_arithmetic,
                WII_ARRAY_SIZE(program), &emitter);
   WII_CHECK_U32(emitter.helper_count, 0);
   differential(program, WII_ARRAY_SIZE(program), setup_fp_nan,
                WII_ARRAY_SIZE(program), &emitter);
}

/* Opcode 4 from the architecture's field layout. The A form has FRD, FRA,
 * FRB, FRC and a five-bit opcode; the X form a ten-bit one. */
#define PS_A(d, a, b, c, xo) \
   ((4u << 26) | ((d) << 21) | ((a) << 16) | ((b) << 11) | ((c) << 6) | ((xo) << 1))
#define PS_X(d, a, b, xo) \
   ((4u << 26) | ((d) << 21) | ((a) << 16) | ((b) << 11) | ((xo) << 1))
/* psq_l, psq_lu, psq_st, psq_stu: W, I and a 12-bit displacement. */
#define PSQ_D(op, fr, ra, w, i, d) \
   (((op) << 26) | ((fr) << 21) | ((ra) << 16) | ((w) << 15) | ((i) << 12) | ((d) & 0xFFFu))
/* psq_lx (6), psq_stx (7), psq_lux (38), psq_stux (39). */
#define PSQ_X(fr, ra, rb, w, i, xo) \
   ((4u << 26) | ((fr) << 21) | ((ra) << 16) | ((rb) << 11) | ((w) << 10) | ((i) << 7) | \
    ((xo) << 1))

/* Run @p program with native paired singles against the interpreter. */
static void
differential_ps(const uint32_t *program, size_t count, setup_fn setup,
                unsigned steps, wii_recomp_emitter *emitter)
{
   exec_side ref;

   side_init(&ref, program, count, setup);
   run_reference(&ref, steps);
   for (size_t o = WII_ARRAY_SIZE(k_optimise); o-- > 0;) {
      exec_side rec;
      wii_recomp_ops with = k_ps_ops;

      with.optimise = k_optimise[o];
      side_init(&rec, program, count, setup);
      run_recompiled(&rec, emitter, &with);
      check_same(&ref, &rec);
      side_free(&rec);
   }
   side_free(&ref);
}

/* Distinct slots, so a swapped lane shows; ps0 holds some doubles that are
 * not singles, which every paired-single operation rounds. */
static void
setup_ps(wii_cpu *cpu, wii_memory *memory)
{
   static const double ps0[8] = {
      1.0 / 3.0, -2.5, 1.0e30, -0.0, 1.0e-40, 3.0e38f, -7.75, 0.1f,
   };
   static const float ps1[8] = {
      0.5f, 3.0f, -1.0e30f, 2.0f, -1.0e-40f, 3.0e38f, 11.0f, -0.0f,
   };
   setup_fp_memory(cpu, memory);
   for (unsigned i = 0; i < 8; i++) {
      cpu->fpr[i] = ps0[i];
      cpu->ps1[i] = ps1[i];
   }
   cpu->xer = 0x80000000u;
}

static void
setup_ps_modes(wii_cpu *cpu, wii_memory *memory)
{
   setup_ps(cpu, memory);
   cpu->fpscr = 0x00000005u; /* NI, round towards zero */
}

static void
setup_ps_special(wii_cpu *cpu, wii_memory *memory)
{
   setup_ps(cpu, memory);
   cpu->fpr[1] = (double) NAN;
   cpu->ps1[2] = (double) INFINITY;
   cpu->fpr[6] = (double) -INFINITY;
   cpu->fpr[3] = 0.0;
   cpu->ps1[7] = 0.0;
}

static const uint32_t k_ps_program[] = {
   PS_A(8, 0, 1, 0, 21),    /* ps_add f8, f0, f1 */
   PS_A(9, 2, 6, 0, 20),    /* ps_sub f9, f2, f6 */
   PS_A(10, 0, 0, 1, 25),   /* ps_mul f10, f0, f1 */
   PS_A(11, 1, 3, 0, 18),   /* ps_div f11, f1, f3 */
   PS_A(12, 0, 0, 6, 12),   /* ps_muls0 f12, f0, f6 */
   PS_A(13, 0, 0, 6, 13),   /* ps_muls1 f13, f0, f6 */
   PS_A(14, 0, 1, 6, 14),   /* ps_madds0 f14, f0, f6, f1 */
   PS_A(15, 0, 1, 6, 15),   /* ps_madds1 f15, f0, f6, f1 */
   PS_A(16, 0, 1, 6, 10),   /* ps_sum0 f16, f0, f6, f1 */
   PS_A(17, 0, 1, 6, 11),   /* ps_sum1 f17, f0, f6, f1 */
   PS_A(18, 0, 1, 6, 28),   /* ps_msub */
   PS_A(19, 0, 1, 6, 29),   /* ps_madd */
   PS_A(20, 2, 1, 6, 30),   /* ps_nmsub */
   PS_A(21, 2, 1, 6, 31),   /* ps_nmadd */
   PS_A(22, 1, 2, 6, 23),   /* ps_sel f22, f1, f6, f2 */
   PS_X(23, 0, 1, 40),      /* ps_neg */
   PS_X(24, 0, 1, 72),      /* ps_mr */
   PS_X(25, 0, 6, 136),     /* ps_nabs */
   PS_X(26, 0, 1, 264),     /* ps_abs */
   PS_X(27, 0, 1, 528),     /* ps_merge00 */
   PS_X(28, 0, 1, 560),     /* ps_merge01 */
   PS_X(29, 0, 1, 592),     /* ps_merge10 */
   PS_X(30, 0, 1, 624),     /* ps_merge11 */
   PS_A(5, 5, 5, 5, 29),    /* ps_madd f5, f5, f5, f5 (overflows) */
   PS_A(0, 0, 0, 0, 14),    /* ps_madds0 f0, f0, f0, f0 */
   0x4E800020u,             /* blr */
};

WII_TEST(recomp_exec_native_paired_singles_match_interpreter)
{
   const setup_fn setups[] = { setup_ps, setup_ps_modes, setup_ps_special };
   wii_recomp_emitter emitter;

   for (size_t i = 0; i < WII_ARRAY_SIZE(setups); i++) {
      differential_ps(k_ps_program, WII_ARRAY_SIZE(k_ps_program), setups[i],
                      WII_ARRAY_SIZE(k_ps_program), &emitter);
      WII_CHECK_U32(emitter.helper_count, 0);
      WII_CHECK_U32(s_execute_calls, 0);
   }
}

WII_TEST(recomp_exec_paired_singles_off_use_the_interpreter)
{
   const wii_recomp_ops without_fp = {
      STUB_LOAD, STUB_STORE, STUB_EXEC, STUB_FP, TABLE_ADDR,
      WII_RECOMP_NATIVE_PS, 0, 0 };
   const wii_recomp_ops *const off[] = { &k_inline_ops, &without_fp };
   const unsigned count = WII_ARRAY_SIZE(k_ps_program);

   for (size_t i = 0; i < WII_ARRAY_SIZE(off); i++) {
      exec_side rec;
      wii_recomp_emitter emitter;

      side_init(&rec, k_ps_program, count, setup_ps);
      run_recompiled(&rec, &emitter, off[i]);
      WII_CHECK_U32(emitter.helper_count, count - 1u);
      side_free(&rec);
   }
}

/* Compares, estimates, record forms and dcbz_l keep the interpreter. */
WII_TEST(recomp_emit_leaves_some_paired_singles_to_the_interpreter)
{
   WII_CHECK(wii_recomp_is_native(PS_A(3, 1, 2, 0, 21)));
   WII_CHECK(wii_recomp_is_native(PSQ_D(56u, 1, 4, 0, 0, 0)));
   WII_CHECK(wii_recomp_is_native(PSQ_X(1, 4, 5, 1, 2, 39)));
   WII_CHECK(!wii_recomp_is_native(PS_A(3, 1, 2, 0, 21) | 1u)); /* ps_add. */
   WII_CHECK(!wii_recomp_is_native(PS_A(3, 0, 2, 0, 24)));      /* ps_res */
   WII_CHECK(!wii_recomp_is_native(PS_A(3, 0, 2, 0, 26)));      /* ps_rsqrte */
   WII_CHECK(!wii_recomp_is_native(PS_X(4, 1, 2, 0)));          /* ps_cmpu0 */
   WII_CHECK(!wii_recomp_is_native(PS_X(0, 4, 5, 1014)));       /* dcbz_l */
   WII_CHECK(!wii_recomp_is_native(PSQ_D(57u, 1, 0, 0, 0, 0))); /* psq_lu, RA=0 */
}

#define PSQ_DATA (DATA_ADDR + 0x100u)

static void
setup_psq(wii_cpu *cpu, wii_memory *memory)
{
   /* Floats: ordinary, denormal, signalling NaN, infinity and -0. */
   static const uint32_t words[] = {
      0x3FC00000u, 0xC0000000u, 0x00000001u, 0x7FA00000u,
      0x7F800000u, 0x80000000u, 0x01807FFFu, 0x12345678u,
   };
   setup_ps(cpu, memory);
   for (uint32_t i = 0; i < 64; i++) {
      WII_CHECK(wii_mem_write(memory, PSQ_DATA + i * 4u, 4,
                              words[i % WII_ARRAY_SIZE(words)]));
   }
   cpu->spr_high[0] = 0;           /* float */
   cpu->spr_high[2] = 0x3F003F00u; /* float, with a scale that must not matter */
   cpu->spr_high[3] = 0x00070007u; /* s16 both ways */
   cpu->spr_high[4] = 0x00000006u; /* loads float, stores s8 */
   cpu->spr_high[5] = 0x00040000u; /* loads u8, stores float */
   cpu->gpr[4] = PSQ_DATA;
   cpu->gpr[5] = 8;
   cpu->gpr[6] = PSQ_DATA + 0x200u;
   cpu->gpr[7] = PSQ_DATA + 0x40u;
   cpu->gpr[8] = PSQ_DATA + 0x200u;
}

/* Every float form runs inline, with the interpreter's values. */
WII_TEST(recomp_exec_float_psq_forms_run_inline)
{
   const uint32_t program[] = {
      PSQ_D(56u, 8, 4, 0, 0, 0),       /* psq_l f8, 0(r4), 0, qr0 */
      PSQ_D(56u, 9, 4, 1, 2, 4),       /* psq_l f9, 4(r4), 1, qr2 */
      PSQ_D(56u, 10, 4, 0, 0, 8),      /* denormal and SNaN */
      PSQ_D(56u, 11, 4, 0, 4, 16),     /* qr4 loads float */
      PSQ_D(56u, 12, 7, 0, 0, -12),    /* negative displacement */
      PSQ_D(57u, 13, 7, 0, 0, -8),     /* psq_lu */
      PSQ_X(14, 4, 5, 0, 0, 6),        /* psq_lx */
      PSQ_X(15, 4, 5, 1, 2, 6),        /* psq_lx, W=1, qr2 */
      PSQ_X(16, 7, 5, 0, 0, 38),       /* psq_lux */
      PSQ_D(60u, 8, 6, 0, 0, 0),       /* psq_st */
      PSQ_D(60u, 0, 6, 0, 2, 8),       /* a double that is not a single */
      PSQ_D(60u, 2, 6, 1, 0, 16),      /* W=1 */
      PSQ_D(60u, 4, 6, 0, 5, 20),      /* denormal range, qr5 stores float */
      PSQ_D(61u, 10, 6, 0, 0, 32),     /* psq_stu */
      PSQ_X(1, 8, 5, 0, 0, 7),         /* psq_stx */
      PSQ_X(3, 8, 5, 1, 2, 39),        /* psq_stux, W=1 */
      PSQ_D(61u, 5, 8, 0, 0, -16),     /* psq_stu backwards */
      0x4E800020u,                     /* blr */
   };
   wii_recomp_emitter emitter;

   differential_ps(program, WII_ARRAY_SIZE(program), setup_psq,
                   WII_ARRAY_SIZE(program), &emitter);
   WII_CHECK_U32(emitter.helper_count, 0);
   WII_CHECK_U32(s_execute_calls, 0);
}

/* Integer types, unaligned and unmapped addresses take the interpreter and
 * come back. The emitter never sees the GQRs: the block tests them. */
WII_TEST(recomp_exec_other_psq_accesses_call_the_interpreter)
{
   const uint32_t program[] = {
      PS_A(20, 0, 7, 0, 21),       /* ps_add: a live FPSCR over the calls */
      PSQ_D(56u, 8, 4, 0, 3, 24),  /* s16 */
      PSQ_D(56u, 9, 4, 0, 5, 24),  /* u8 */
      PSQ_D(60u, 8, 6, 0, 3, 0),   /* s16 */
      PSQ_D(60u, 9, 6, 0, 4, 8),   /* s8 */
      PSQ_D(56u, 10, 4, 0, 0, 2),  /* unaligned */
      PSQ_D(60u, 1, 6, 1, 0, 33),  /* unaligned */
      PSQ_D(57u, 11, 7, 0, 3, 4),  /* update through the interpreter */
      0x39407000u,                 /* li r10, 0x7000 */
      PSQ_D(56u, 14, 10, 0, 0, 0), /* physical address: not in the table */
      PSQ_D(60u, 14, 10, 0, 0, 8),
      PS_A(21, 20, 7, 0, 21),
      0x4E800020u,                 /* blr */
   };
   wii_recomp_emitter emitter;

   differential_ps(program, WII_ARRAY_SIZE(program), setup_psq,
                   WII_ARRAY_SIZE(program), &emitter);
   WII_CHECK_U32(emitter.helper_count, 0);
   WII_CHECK_U32(s_execute_calls, 9);
}

/* The SDK's DCInvalidateRange: a counted loop that never leaves the chain. */
WII_TEST(recomp_exec_cache_instructions_emit_nothing)
{
   const uint32_t program[] = {
      0x38600003u, /* li r3, 3 */
      0x7C6903A6u, /* mtctr r3 */
      0x7C0023ACu, /* dcbi 0, r4 */
      0x7C00222Cu, /* dcbt 0, r4 */
      0x7C0021ECu, /* dcbtst 0, r4 */
      0x38840020u, /* addi r4, r4, 32 */
      0x7C0004ACu, /* sync */
      0x7C0006ACu, /* eieio */
      0x4C00012Cu, /* isync */
      0x38A50001u, /* addi r5, r5, 1 */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_psq,
                WII_ARRAY_SIZE(program), &emitter);
   WII_CHECK_U32(emitter.helper_count, 0);
   WII_CHECK_U32(s_execute_calls, 0);
}

static void
setup_psq_page_end(wii_cpu *cpu, wii_memory *memory)
{
   setup_psq(cpu, memory);
   cpu->gpr[4] = 0x807FFFFCu; /* the last word of the table's page */
}

/* The second element of a pair would start on another page. */
WII_TEST(recomp_exec_psq_across_a_page_takes_the_interpreter)
{
   const uint32_t program[] = {
      PSQ_D(56u, 8, 4, 0, 0, 0),
      0x4E800020u,
   };
   wii_recomp_emitter emitter;

   differential_ps(program, WII_ARRAY_SIZE(program), setup_psq_page_end, 1,
                   &emitter);
   WII_CHECK_U32(s_execute_calls, 1);
}

/* The longest block of the longest paired-single code fits and branches
 * reach. */
WII_TEST(recomp_exec_full_block_of_paired_singles)
{
   uint32_t program[WII_RECOMP_MAX_BLOCK];
   wii_recomp_emitter emitter;

   for (unsigned i = 0; i < WII_RECOMP_MAX_BLOCK - 1u; i++) {
      program[i] = (i % 3u) == 0 ? PSQ_X(8, 4, 11, 0, 0, 38)
                 : (i % 3u) == 1 ? PS_A(9, 8, 1, 2, 29)
                                 : PSQ_X(9, 8, 11, 0, 0, 39);
   }
   program[WII_RECOMP_MAX_BLOCK - 1u] = 0x4E800020u;
   differential_ps(program, WII_ARRAY_SIZE(program), setup_psq,
                   WII_ARRAY_SIZE(program), &emitter);
   WII_CHECK_U32(emitter.helper_count, 0);
   WII_CHECK_U32(s_execute_calls, 0);
}

/* The guest FPSCR must be in the context at every call out of the block and
 * back in the host afterwards. */
WII_TEST(recomp_exec_native_fp_status_survives_calls)
{
   const uint32_t program[] = {
      0xED003824u, /* fdivs f8, f0, f7 (sets XX) */
      0xFD20048Eu, /* mffs f9 (interpreter) */
      0xED4001F2u, /* fmuls f10, f0, f7 */
      0x80C40002u, /* lwz r6, 2(r4) (unaligned: helper) */
      0xED60382Au, /* fadds f11, f0, f7 */
      0xFF80110Cu, /* mtfsfi 7, 1 (interpreter) */
      0xFD80301Cu, /* fctiw f12, f6 */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_fp_arithmetic,
                WII_ARRAY_SIZE(program), &emitter);
   WII_CHECK_U32(emitter.helper_count, 2);
}

/* Enabling an exception ends the block: native arithmetic cannot trap. */
WII_TEST(recomp_exec_enabling_fp_exceptions_leaves_the_block)
{
   const uint32_t program[] = {
      0xED00382Au, /* fadds f8, f0, f7 */
      0xFF01010Cu, /* mtfsfi 6, 0 */
      0xFF01810Cu, /* mtfsfi 6, 8 (VE), the exit */
      0xED213828u, /* fsubs f9, f1, f7 */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_fp_arithmetic, 3,
                &emitter);
}

static void
setup_fp_off(wii_cpu *cpu, wii_memory *memory)
{
   setup_inline(cpu, memory);
   wii_cpu_set_guest_mode(cpu, true);
   cpu->msr = WII_MSR_EE | WII_MSR_RI;
}

/* With MSR[FP] clear the block stops at its first floating-point instruction,
 * whichever kind it is, with the registers written before it stored. */
WII_TEST(recomp_exec_fp_unavailable_exits_precisely)
{
   static const uint32_t fp[] = {
      0xC0240000u, /* lfs f1, 0(r4) */
      0xEC21102Au, /* fadds f1, f1, f2 */
      0x1021102Au, /* ps_add f1, f1, f2 */
      0xE0240000u, /* psq_l f1, 0(r4), 0, qr0 */
      0xFC20048Eu, /* mffs f1, through the interpreter */
   };
   for (size_t i = 0; i < WII_ARRAY_SIZE(fp); i++) {
      const uint32_t program[] = {
         0x38600001u, /* li r3, 1 */
         0x2C030001u, /* cmpwi r3, 1 */
         fp[i],
         0x38600002u, /* li r3, 2 */
         0xEC21102Au, /* fadds f1, f1, f2 */
         0x4E800020u, /* blr */
      };
      wii_recomp_emitter emitter;

      differential(program, WII_ARRAY_SIZE(program), setup_fp_off, 3, &emitter);
      WII_CHECK_U32(s_execute_calls, 1u);
   }
}

/* --- Register cache --- */

/* Registers written earlier in the block must be in the context when a later
 * access faults, or goes to a helper, or an interpreted instruction reads
 * them; more of them than the cache holds, so some are evicted. */
static void
setup_cache(wii_cpu *cpu, wii_memory *memory)
{
   setup_inline(cpu, memory);
   wii_cpu_set_guest_mode(cpu, true);
   cpu->gpr[22] = 0x81000000u; /* past the end of MEM1 */
}

WII_TEST(recomp_exec_cached_registers_are_exact_at_a_fault)
{
   const uint32_t program[] = {
      0x38600001u, /* li r3, 1 */
      0x38800002u, /* li r4, 2 */
      0x38A00003u, /* li r5, 3 */
      0x38C00004u, /* li r6, 4 */
      0x38E00005u, /* li r7, 5 */
      0x39000006u, /* li r8, 6 */
      0x39200007u, /* li r9, 7 */
      0x39400008u, /* li r10, 8 */
      0x39600009u, /* li r11, 9 */
      0x3980000Au, /* li r12, 10 */
      0x39A0000Bu, /* li r13, 11 (evicts r3) */
      0x7DC32214u, /* add r14, r3, r4 */
      0x81F40000u, /* lwz r15, 0(r20) (inline) */
      0x7E0F1A14u, /* add r16, r15, r3 */
      0x82340002u, /* lwz r17, 2(r20) (helper) */
      0x7E518214u, /* add r18, r17, r16 */
      0x7D720114u, /* adde r11, r18, r0 (interpreter) */
      0x3A6B0001u, /* addi r19, r11, 1 */
      0x96750004u, /* stwu r19, 4(r21) */
      0x86F60004u, /* lwzu r23, 4(r22) -> DSI */
      0x38600063u, /* li r3, 99 */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_cache, 20, &emitter);
}

/* A load that replaces a register the block already holds, inline and
 * through the helper, and a store of one just computed. */
WII_TEST(recomp_exec_cached_registers_follow_helper_loads)
{
   const uint32_t program[] = {
      0x39000001u, /* li r8, 1 */
      0x39200002u, /* li r9, 2 */
      0x81140002u, /* lwz r8, 2(r20) (helper) */
      0x7D484A14u, /* add r10, r8, r9 */
      0x81340000u, /* lwz r9, 0(r20) */
      0x7D684A14u, /* add r11, r8, r9 */
      0x91750003u, /* stw r11, 3(r21) (helper) */
      0x85940001u, /* lwzu r12, 1(r20) (helper) */
      0x7DACA214u, /* add r13, r12, r20 */
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_inline,
                WII_ARRAY_SIZE(program), &emitter);
}

/* --- Random blocks --- */

static uint32_t s_random;

static uint32_t
random_u32(void)
{
   s_random ^= s_random << 13;
   s_random ^= s_random >> 17;
   s_random ^= s_random << 5;
   return s_random;
}

static unsigned
random_below(unsigned n)
{
   return random_u32() % n;
}

static uint32_t
random_value(void)
{
   static const uint32_t edges[] = {
      0, 1, 2, 31, 32, 0x7FFFu, 0x8000u, 0x7FFFFFFFu, 0x80000000u,
      0xFFFFFFFFu, 0xFFFF8000u,
   };
   return random_below(3) == 0 ? edges[random_below(WII_ARRAY_SIZE(edges))]
                               : random_u32();
}

#define ENC(op, rt, ra, low)                                              \
   (((uint32_t) (op) << 26) | ((uint32_t) (rt) << 21) |                   \
    ((uint32_t) (ra) << 16) | ((uint32_t) (low) & 0xFFFFu))
#define ENC_X(rt, ra, rb, xo, rc)                                         \
   ENC(31, rt, ra, ((rb) << 11) | ((xo) << 1) | (rc))

/* r0 and r3-r18 hold data and are written; r20-r25 are bases, r26-r28 small
 * indexes; only update forms write a base. */
static unsigned
random_data(void)
{
   const unsigned r = random_below(17);
   /* Favour a few, so values are reused. */
   return random_below(2) ? 3u + random_below(4) : r == 16 ? 0u : 3u + r;
}

static unsigned
random_source(void)
{
   return random_below(5) ? random_data() : random_below(32);
}

static uint32_t
random_alu(void)
{
   const unsigned d = random_data();
   const unsigned a = random_source();
   const unsigned b = random_source();
   const unsigned rc = random_below(4) == 0;
   const unsigned field = random_below(3) ? 0 : random_below(8);

   switch (random_below(12)) {
   case 0: { /* addi, addis */
      return ENC(14 + random_below(2), d, random_below(4) ? a : 0,
                 random_value());
   }
   case 1: { /* mulli, subfic, addic, addic. */
      static const unsigned op[] = { 7, 8, 12, 13 };
      return ENC(op[random_below(4)], d, a, random_value());
   }
   case 2: /* ori .. andis. */
      return ENC(24 + random_below(6), a, d, random_value());
   case 3: { /* two sources, result in rD */
      static const unsigned xo[] = { 8, 10, 11, 40, 75, 235, 266, 136, 138 };
      return ENC_X(d, a, b, xo[random_below(9)], rc);
   }
   case 4: { /* two sources, result in rA */
      static const unsigned xo[] = { 24, 28, 60, 124, 284, 316, 412, 444, 476,
                                     536, 792 };
      return ENC_X(a, d, b, xo[random_below(11)], rc);
   }
   case 5: { /* one source */
      static const unsigned xo[] = { 26, 922, 954 };
      if (random_below(3) == 0) { /* subfze, addze, subfme, addme */
         return ENC_X(d, a, 0, 200 + 2 * random_below(2) +
                                  32 * random_below(2), rc);
      }
      return random_below(4) ? ENC_X(a, d, 0, xo[random_below(3)], rc)
                             : ENC_X(d, a, 0, 104, rc); /* neg */
   }
   case 6: { /* rlwimi, rlwinm, rlwnm */
      static const unsigned op[] = { 20, 21, 23 };
      const unsigned which = op[random_below(3)];
      return ENC(which, a, d,
                 ((which == 23 ? b : random_below(32)) << 11) |
                 (random_below(32) << 6) | (random_below(32) << 1) | rc);
   }
   case 7: /* srawi */
      return ENC_X(a, d, random_below(32), 824, rc);
   case 8: /* cmpli, cmpi */
   case 9:
      return ENC(10 + random_below(2), field << 2, a,
                 random_below(2) ? random_below(4) : random_value());
   case 10: /* cmp, cmpl */
      return ENC_X(field << 2, a, b, random_below(2) ? 32 : 0, 0);
   default:
      switch (random_below(4)) {
      case 0: /* mfcr */
         return ENC_X(d, 0, 0, 19, 0);
      case 1: /* mtcrf */
         return ENC(31, a, 0, (random_below(256) << 12) | (144 << 1));
      case 2: { /* mfspr XER, LR, CTR */
         static const unsigned spr[] = { 1, 8, 9 };
         return ENC_X(d, spr[random_below(3)], 0, 339, 0);
      }
      default: { /* mtspr */
         static const unsigned spr[] = { 1, 8, 9 };
         return ENC_X(a, spr[random_below(3)], 0, 467, 0);
      }
      }
   }
}

static uint32_t
random_memory(void)
{
   const unsigned base = 20 + random_below(6);
   const unsigned index = 26 + random_below(3);
   int32_t d = (int32_t) random_below(33) - 16;

   if (random_below(3)) {
      d *= 4; /* mostly aligned */
   }
   if (random_below(5) == 0) { /* FP */
      const unsigned fr = random_below(8);
      const unsigned op = 48 + random_below(8);
      if (random_below(6) == 0) {
         return ENC_X(fr, base, index, 983, 0); /* stfiwx */
      }
      if (random_below(3) == 0) {
         return ENC_X(fr, base, index, 535 + 32 * (op - 48), 0);
      }
      return ENC(op, fr, base, d);
   }
   const bool indexed = random_below(3) == 0;
   const unsigned which = random_below(14); /* lwz .. sthu */
   const unsigned op = 32 + which;
   const bool load = op < 36 || (op >= 40 && op < 44);
   const bool update = (op & 1u) != 0;
   unsigned rt = load ? random_data() : random_source();

   if (load && update && rt == base) {
      rt = 3;
   }
   if (indexed) {
      static const unsigned xo[] = { 23, 55, 87, 119, 151, 183, 215, 247, 279,
                                     311, 343, 375, 407, 439 };
      if (!update && random_below(5) == 0) {
         return ENC_X(rt, 0, base, xo[which], 0); /* RA = 0 */
      }
      return ENC_X(rt, base, index, xo[which], 0);
   }
   return ENC(op, rt, !update && random_below(16) == 0 ? 0 : base, d);
}

/* Paired singles and quantized accesses, between which the register cache
 * has to survive. Moves only: arithmetic has its own tests. */
static uint32_t
random_paired(void)
{
   static const unsigned move[] = { 40, 72, 136, 264, 528, 560, 592, 624 };
   static const unsigned indexed[] = { 6, 7, 38, 39 };
   static const unsigned displaced[] = { 56, 57, 60, 61 };
   const unsigned fr = random_below(8);
   const unsigned base = 20 + random_below(6);
   const unsigned one = random_below(2);
   const unsigned gqr = random_below(8);
   const unsigned which = random_below(4);

   if (random_below(4) == 0) {
      const unsigned xo = move[random_below(8)];
      return PS_X(fr, xo < 528 ? 0 : random_below(8), random_below(8), xo);
   }
   if (random_below(2)) {
      return PSQ_X(fr, base, 26 + random_below(3), one, gqr, indexed[which]);
   }
   return PSQ_D(displaced[which], fr, base, one, gqr,
                (random_below(33) - 16u) * (random_below(4) ? 4u : 1u));
}

/* Instructions that run in the interpreter between native ones. */
static uint32_t
random_other(void)
{
   const unsigned d = random_data();

   switch (random_below(4)) {
   case 0:
      return ENC_X(d, random_source(), random_source(), 138, 0); /* adde */
   case 1:
      return 0x4CC63182u; /* crxor 6,6,6 */
   case 2:
      return ENC(46, 29, 20 + random_below(6), 4 * random_below(8)); /* lmw */
   default:
      return ENC(47, 18, 20 + random_below(6), 4 * random_below(8)); /* stmw */
   }
}

/* Whether random programs use paired singles. */
static bool s_random_paired;

static unsigned
random_program(uint32_t *program)
{
   const unsigned body = 1 + random_below(random_below(4) ? 16 : 56);
   const unsigned memory = random_below(4); /* share of accesses */

   for (unsigned i = 0; i < body; i++) {
      program[i] = random_below(20) == 0 ? random_other()
                 : s_random_paired && random_below(3) == 0 ? random_paired()
                 : random_below(8) < memory ? random_memory() : random_alu();
      /* A compare just before the branch is the common shape. */
      if (i + 1 == body && random_below(2)) {
         program[i] = ENC(11, 0, random_source(), random_below(4));
      }
   }
   switch (random_below(8)) {
   case 0:
      program[body] = 0x4E800020u; /* blr */
      break;
   case 1:
      program[body] = 0x48000040u | random_below(2); /* b, bl */
      break;
   case 2: { /* bdnz, bdz */
      program[body] = ENC(16, 16 + 2 * random_below(2), 0,
                          0x40 | random_below(2));
      break;
   }
   default: /* bc on a CR bit, mostly of CR0 */
      program[body] = ENC(16, random_below(2) ? 12 : 4,
                          random_below(3) ? random_below(4) : random_below(32),
                          0x40 | random_below(2));
      break;
   }
   return body + 1;
}

static uint32_t
random_address(void)
{
   const uint32_t offset = 0x400u + random_below(0x100) * 4u +
                           (random_below(4) ? 0u : random_below(4));

   switch (random_below(24)) {
   case 0:
      return 0x81000000u + offset; /* unmapped */
   case 1:
      return 0xCC006000u + offset; /* device registers */
   case 2:
      return 0xC0000000u + (DATA_ADDR & 0x00FFFFFFu) + offset; /* uncached */
   case 3:
      return (DATA_ADDR & 0x00FFFFFFu) + offset; /* physical */
   default:
      return DATA_ADDR + offset;
   }
}

static uint32_t s_case_seed;

static void
setup_random(wii_cpu *cpu, wii_memory *memory)
{
   const uint32_t saved = s_random;

   s_random = s_case_seed;
   wii_cpu_set_guest_mode(cpu, random_below(2) != 0);
   for (unsigned i = 0; i < 32; i++) {
      cpu->gpr[i] = random_value();
   }
   for (unsigned i = 20; i < 26; i++) {
      cpu->gpr[i] = random_address();
   }
   for (unsigned i = 26; i < 29; i++) {
      cpu->gpr[i] = random_below(17) * 4u + (random_below(4) ? 0u : 1u);
   }
   for (unsigned i = 0; i < 8; i++) {
      cpu->fpr[i] = (double) (int32_t) random_u32() / 16.0;
      cpu->ps1[i] = i;
   }
   for (unsigned i = 0; i < 8; i++) { /* GQRs: float, or an integer type */
      static const uint32_t types[] = { 0, 0, 0, 4, 5, 6, 7 };
      cpu->spr_high[i] = types[random_below(7)] | types[random_below(7)] << 16;
   }
   cpu->cr = random_u32();
   cpu->xer = random_u32() & 0xE0000000u;
   cpu->ctr = random_below(2) ? 1u : random_u32();
   cpu->lr = random_u32() & ~3u;
   for (uint32_t i = 0; i < 0x1000u; i += 4u) {
      WII_CHECK(wii_mem_write(memory, DATA_ADDR + i, 4, random_u32()));
   }
   s_random = saved;
}

/* The interpreter runs the block, until a fault or halt takes it elsewhere. */
static void
run_reference_block(exec_side *side, unsigned count)
{
   for (unsigned i = 0; i < count && side->cpu.halt == WII_HALT_NONE; i++) {
      if (side->cpu.pc != GUEST_ADDR + i * 4u) {
         return;
      }
      wii_cpu_step(&side->cpu);
   }
}

static void
check_random_blocks(uint32_t seed, unsigned cases)
{
   const wii_recomp_ops *const ops[] = {
      s_random_paired ? &k_ps_ops : &k_inline_ops, &k_fp_ops };
   unsigned faults = 0;

   s_random = seed;
   for (unsigned n = 0; n < cases; n++) {
      uint32_t program[WII_RECOMP_MAX_BLOCK];
      const unsigned count = random_program(program);
      exec_side ref;
      wii_recomp_block block;

      s_case_seed = random_u32() | 1u;
      side_init(&ref, program, count, setup_random);
      WII_CHECK(wii_recomp_discover(&ref.memory, GUEST_ADDR, &block));
      run_reference_block(&ref, block.count);
      faults += ref.cpu.exception_count != 0 || ref.cpu.halt != WII_HALT_NONE;
      for (size_t o = 0; o < WII_ARRAY_SIZE(k_optimise); o++) {
         for (size_t i = 0; i < WII_ARRAY_SIZE(ops); i++) {
            exec_side rec;
            wii_recomp_emitter emitter;
            wii_recomp_ops with = *ops[i];
            bool same;

            with.optimise = k_optimise[o];
            side_init(&rec, program, count, setup_random);
            run_recompiled(&rec, &emitter, &with);
            same = memcmp(ref.cpu.gpr, rec.cpu.gpr, sizeof(ref.cpu.gpr)) == 0 &&
                   ref.cpu.cr == rec.cpu.cr && ref.cpu.xer == rec.cpu.xer &&
                   ref.cpu.pc == rec.cpu.pc && ref.cpu.halt == rec.cpu.halt;
            check_same(&ref, &rec);
            /* Low memory, guest code and data; the harness's own code and
             * stubs lie above. */
            same = same && memcmp(ref.mem1, rec.mem1, EXIT_ADDR & 0xFFFFFu) == 0 &&
                   memcmp(ref.mem1 + 0x8000, rec.mem1 + 0x8000, 0x8000) == 0;
            WII_CHECK(same);
            if (!same) {
               for (unsigned r = 0; r < 32; r++) {
                  if (ref.cpu.gpr[r] != rec.cpu.gpr[r]) {
                     fprintf(stderr, "r%u %08X != %08X\n", r, rec.cpu.gpr[r],
                             ref.cpu.gpr[r]);
                  }
               }
               fprintf(stderr, "cr %08X %08X xer %08X %08X pc %08X %08X\n",
                       rec.cpu.cr, ref.cpu.cr, rec.cpu.xer, ref.cpu.xer,
                       rec.cpu.pc, ref.cpu.pc);
               fprintf(stderr, "random block %u, seed %08X, optimise %u, "
                       "ops %zu, %u words:\n", n, seed, with.optimise, i,
                       block.count);
               for (unsigned w = 0; w < block.count; w++) {
                  fprintf(stderr, "  %08X\n", program[w]);
               }
               side_free(&rec);
               side_free(&ref);
               return;
            }
            side_free(&rec);
         }
      }
      side_free(&ref);
   }
   /* Both outcomes are exercised. */
   WII_CHECK(faults > cases / 20 && faults < cases * 3 / 4);
}

WII_TEST(recomp_exec_random_blocks_match_interpreter)
{
   check_random_blocks(0x1D872B41u, 1500);
}

WII_TEST(recomp_exec_random_paired_blocks_match_interpreter)
{
   s_random_paired = true;
   check_random_blocks(0x5EED4A11u, 1500);
   s_random_paired = false;
}

static void
setup_psq_cached(wii_cpu *cpu, wii_memory *memory)
{
   setup_psq(cpu, memory);
   for (unsigned i = 20; i < 32; i++) {
      cpu->gpr[i] = i * 0x01010101u;
   }
}

/* Ten modified registers fill the cache, so the address of an indexed psq
 * evicts one. Whichever check then sends the access to the interpreter, all
 * registers have to reach the context. */
WII_TEST(recomp_exec_psq_slow_paths_keep_cached_registers)
{
   for (unsigned gqr = 0; gqr < 6; gqr++) {
      for (unsigned form = 0; form < 4; form++) {
         static const unsigned xo[] = { 6, 7, 38, 39 };
         uint32_t program[24];
         size_t n = 0;
         wii_recomp_emitter emitter;

         for (unsigned i = 0; i < 10; i++) { /* addi rN, rN, 1 */
            program[n++] = (14u << 26) | ((20 + i) << 21) | ((20 + i) << 16) | 1u;
         }
         program[n++] = PSQ_X(8, 8, 5, 0, gqr, xo[form]);
         program[n++] = PSQ_D(form & 1u ? 61u : 57u, 9, 6, 0, gqr, 8);
         for (unsigned i = 0; i < 10; i++) {
            program[n++] = (14u << 26) | ((20 + i) << 21) | ((20 + i) << 16) | 2u;
         }
         program[n++] = 0x4E800020u; /* blr */
         differential_ps(program, n, setup_psq_cached, (unsigned) n, &emitter);
      }
   }
}

static void
setup_odd_lr(wii_cpu *cpu, wii_memory *memory)
{
   (void) memory;
   cpu->lr = 0x80005007u;
}

/* blr ignores the low two bits of LR, and leaves LR as it was. */
WII_TEST(recomp_exec_blr_masks_the_low_bits_of_lr)
{
   const uint32_t program[] = {
      0x4E800020u, /* blr */
   };
   wii_recomp_emitter emitter;

   differential(program, WII_ARRAY_SIZE(program), setup_odd_lr, 1, &emitter);
}

/* --- Conditional branches on the host's CR0 --- */

static unsigned s_cr_case;

static void
setup_cr_branch(wii_cpu *cpu, wii_memory *memory)
{
   static const uint32_t values[] = { 0, 1, 0xFFFFFFFFu, 0x80000000u };
   (void) memory;
   cpu->gpr[3] = values[s_cr_case & 3u];
   cpu->gpr[4] = 1;
   cpu->gpr[6] = DATA_ADDR;
   cpu->cr = (s_cr_case & 4u) ? 0xFFFFFFFFu : 0;
   cpu->xer = (s_cr_case & 8u) ? 0x80000000u : 0;
}

/* Every bit and both senses, with what may stand between the compare and the
 * branch: nothing, an add, a load (which clobbers host CR0), an mtcrf
 * (which changes the field), and an interpreted crxor. */
WII_TEST(recomp_exec_branch_after_compare_matches_interpreter)
{
   static const uint32_t between[] = {
      0x60000000u, /* nop (ori r0,r0,0) */
      0x7CA41A14u, /* add r5, r4, r3 */
      0x80A60000u, /* lwz r5, 0(r6) */
      0x7C8FF120u, /* mtcrf 0xFF, r4 */
      0x4CC63182u, /* crxor 6,6,6 */
   };
   static const uint32_t compares[] = {
      0x2C030000u, /* cmpwi cr0, r3, 0 */
      0x2F030000u, /* cmpwi cr6, r3, 0 */
      0x7C632215u, /* add. r3, r3, r4 */
   };
   wii_recomp_emitter emitter;

   for (size_t c = 0; c < WII_ARRAY_SIZE(compares); c++) {
      const unsigned field = c == 1 ? 6u : 0u;

      for (size_t b = 0; b < WII_ARRAY_SIZE(between); b++) {
         for (unsigned bit = 0; bit < 4; bit++) {
            for (unsigned bo = 4; bo <= 12; bo += 8) {
               const uint32_t program[] = {
                  compares[c],
                  between[b],
                  0x40000040u | (bo << 21) | ((field * 4u + bit) << 16),
               };

               for (s_cr_case = 0; s_cr_case < 16; s_cr_case += 5) {
                  differential(program, WII_ARRAY_SIZE(program),
                               setup_cr_branch, 3, &emitter);
               }
            }
         }
      }
   }
}

/* --- Indirect branches --- */

static unsigned s_indirect_case;

static void
setup_indirect(wii_cpu *cpu, wii_memory *memory)
{
   (void) memory;
   /* The low two bits are ignored by the branch and kept by LR and CTR. */
   cpu->lr = 0x80005007u;
   cpu->ctr = (s_indirect_case & 1u) ? 0x80006005u : 1u;
   cpu->cr = (s_indirect_case & 2u) ? 0xFFFFFFFFu : 0;
   cpu->gpr[3] = (s_indirect_case & 4u) ? 1u : 0;
   cpu->xer = (s_indirect_case & 2u) ? 0x80000000u : 0;
}

/* bclr and bcctr with every condition the interpreter takes, with and
 * without a link, straight after a compare and after an add. bclrl goes to
 * the old LR. */
WII_TEST(recomp_exec_indirect_branches_match_interpreter)
{
   static const unsigned conditions[] = { 4, 12, 16, 18, 20 };
   wii_recomp_emitter emitter;

   for (unsigned xo = 16; xo <= 528; xo += 512) {
      for (size_t c = 0; c < WII_ARRAY_SIZE(conditions); c++) {
         if (xo == 528 && (conditions[c] == 16 || conditions[c] == 18)) {
            continue; /* invalid: it would count down its own target */
         }
         for (unsigned bi = 0; bi < 8; bi++) {
            for (unsigned link = 0; link < 2; link++) {
               const uint32_t program[] = {
                  0x2C030000u, /* cmpwi r3, 0 */
                  bi & 4u ? 0x7CA41A14u : 0x60000000u, /* add; nop */
                  0x4C000000u | (conditions[c] << 21) | (bi << 16) |
                     (xo << 1) | link,
               };

               for (s_indirect_case = 0; s_indirect_case < 8;
                    s_indirect_case++) {
                  differential(program, WII_ARRAY_SIZE(program),
                               setup_indirect, 3, &emitter);
               }
               WII_CHECK_U32(emitter.helper_count, 0);
            }
         }
      }
   }
}

static void
put_jump(exec_side *side, uint32_t slot_pc, uint32_t pc, uint32_t chain)
{
   const uint32_t slot = JUMPS_ADDR + wii_recomp_jump_slot(slot_pc) * 8u;

   WII_CHECK(wii_mem_write(&side->memory, slot, 4, pc));
   WII_CHECK(wii_mem_write(&side->memory, slot + 4u, 4, chain));
}

static void
setup_call(wii_cpu *cpu, wii_memory *memory)
{
   (void) memory;
   cpu->gpr[3] = 100;
   cpu->gpr[4] = 200;
   cpu->ctr = GUEST_ADDR + 8u;
}

/*
 * Block A (addi, bctrl) calls block B (addi, blr), which returns to B itself
 * once: bctrl leaves LR at GUEST_ADDR + 8. B is in the jump table as
 * @p slot_pc says. The chain must stop where the interpreter is after
 * @p steps instructions.
 */
static void
check_indirect_chain(uint32_t slot_pc, int32_t budget, unsigned steps)
{
   const uint32_t program[] = {
      0x38630001u, /* addi r3, r3, 1 */
      0x4E800421u, /* bctrl */
      0x38840001u, /* addi r4, r4, 1 */
      0x4E800020u, /* blr */
   };
   exec_side ref;
   exec_side rec;
   wii_recomp_emitter block_a;
   wii_recomp_emitter block_b;

   side_init(&ref, program, WII_ARRAY_SIZE(program), setup_call);
   side_init(&rec, program, WII_ARRAY_SIZE(program), setup_call);
   emit_at(&rec, GUEST_ADDR, CODE_ADDR, 0, &block_a);
   emit_at(&rec, GUEST_ADDR + 8u, CODE_B_ADDR, 0, &block_b);
   put_jump(&rec, GUEST_ADDR + 8u, slot_pc,
            CODE_B_ADDR + (uint32_t) block_b.chain_entry * 4u);
   const int32_t left = run_chained(&rec, CODE_ADDR, budget);
   run_reference(&ref, steps);
   WII_CHECK_U32((uint32_t) (budget - left), steps);
   check_same(&ref, &rec);
   side_free(&ref);
   side_free(&rec);
}

WII_TEST(recomp_exec_indirect_branch_chains_through_the_jump_table)
{
   static const uint32_t with[] = { WII_RECOMP_OPT_JUMPS, WII_RECOMP_OPT_ALL };

   for (size_t o = 0; o < WII_ARRAY_SIZE(with); o++) {
      s_optimise = with[o];
      /* A, then B until the budget is gone: 2 instructions each. */
      check_indirect_chain(GUEST_ADDR + 8u, 6, 6);
      check_indirect_chain(GUEST_ADDR + 8u, 7, 8);
      /* No budget left after A. */
      check_indirect_chain(GUEST_ADDR + 8u, 2, 2);
      /* An empty slot, and one another address has taken. */
      check_indirect_chain(WII_RECOMP_JUMP_EMPTY, 100, 2);
      check_indirect_chain(GUEST_ADDR + 8u + WII_RECOMP_JUMP_SLOTS * 4u, 100,
                           2);
   }
   /* Without the flag every indirect branch returns. */
   s_optimise = WII_RECOMP_OPT_ALL & ~WII_RECOMP_OPT_JUMPS;
   check_indirect_chain(GUEST_ADDR + 8u, 100, 2);
   s_optimise = 0;
}

WII_TEST(recomp_jump_table_clear_empties_every_slot)
{
   static wii_recomp_jump table[WII_RECOMP_JUMP_SLOTS];

   wii_recomp_jump_table_clear(table);
   for (unsigned i = 0; i < WII_RECOMP_JUMP_SLOTS; i++) {
      WII_CHECK_U32(table[i].pc, WII_RECOMP_JUMP_EMPTY);
   }
   WII_CHECK(wii_recomp_jump_slot(0x80004000u) !=
             wii_recomp_jump_slot(0x80004004u));
   WII_CHECK(wii_recomp_jump_slot(0xFFFFFFFCu) < WII_RECOMP_JUMP_SLOTS);
}
