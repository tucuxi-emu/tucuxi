/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdlib.h>

#include "wii/cpu.h"

typedef struct supervisor_fixture
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_cpu cpu;
} supervisor_fixture;

static void
fixture_init(supervisor_fixture *fixture)
{
   fixture->mem1 = calloc(1, 0x100000);
   fixture->mem2 = calloc(1, 0x100000);
   WII_CHECK(fixture->mem1 != NULL);
   WII_CHECK(fixture->mem2 != NULL);
   WII_CHECK(wii_memory_init(&fixture->memory, fixture->mem1, 0x100000,
                             fixture->mem2, 0x100000));
   wii_cpu_init(&fixture->cpu, &fixture->memory, 0x80003100u);
   wii_cpu_set_guest_mode(&fixture->cpu, true);
}

static void
fixture_free(supervisor_fixture *fixture)
{
   free(fixture->mem1);
   free(fixture->mem2);
}

static void
put32(supervisor_fixture *fixture, uint32_t address, uint32_t value)
{
   WII_CHECK(wii_mem_write(&fixture->memory, address, 4, value));
}

static uint32_t
put_branch(uint32_t from, uint32_t to)
{
   const int32_t offset = (int32_t) (to - from);
   return 0x48000000u | ((uint32_t) offset & 0x03FFFFFCu);
}

/* Handler that records a flag and skips the faulting instruction. */
static void
put_skip_handler(supervisor_fixture *fixture, uint32_t vector, uint32_t handler,
                 uint32_t flag_address)
{
   put32(fixture, vector, put_branch(vector, handler));

   uint32_t pc = handler;
   put32(fixture, pc, 0x38A00001u); pc += 4; /* li r5, 1 */
   put32(fixture, pc, 0x3CC08000u); pc += 4; /* lis r6, 0x8000 */
   put32(fixture, pc, 0x90A60000u | (flag_address & 0xFFFFu)); pc += 4; /* stw r5, flag(r6) */
   put32(fixture, pc, 0x7CFA02A6u); pc += 4; /* mfspr r7, 26 (SRR0) */
   put32(fixture, pc, 0x38E70004u); pc += 4; /* addi r7, r7, 4 */
   put32(fixture, pc, 0x7CFA03A6u); pc += 4; /* mtspr 26, r7 */
   put32(fixture, pc, 0x4C000064u);          /* rfi */
}

WII_TEST(supervisor_dsi_handler_resumes)
{
   supervisor_fixture fixture;
   fixture_init(&fixture);

   put_skip_handler(&fixture, 0x80000300u, 0x80000380u, 0x80002000u);

   put32(&fixture, 0x80003100u, 0x3C607000u); /* lis r3, 0x7000 */
   put32(&fixture, 0x80003104u, 0x80630000u); /* lwz r3, 0(r3) -> faults */
   put32(&fixture, 0x80003108u, 0x38800011u); /* li r4, 0x11 */
   put32(&fixture, 0x8000310Cu, 0x3CA08000u); /* lis r5, 0x8000 */
   put32(&fixture, 0x80003110u, 0x90852004u); /* stw r4, 0x2004(r5) */
   put32(&fixture, 0x80003114u, 0x48000000u); /* b . */

   WII_CHECK(wii_cpu_run(&fixture.cpu, 40) == WII_HALT_STEP_LIMIT);
   WII_CHECK_U32(fixture.cpu.dar, 0x70000000u);
   WII_CHECK_U32(fixture.cpu.dsisr, WII_DSISR_NOT_FOUND);
   WII_CHECK_U32(fixture.cpu.srr0, 0x80003108u);

   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80002000u, 4, &value));
   WII_CHECK_U32(value, 1u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80002004u, 4, &value));
   WII_CHECK_U32(value, 0x11u);

   fixture_free(&fixture);
}

WII_TEST(supervisor_syscall_vector)
{
   supervisor_fixture fixture;
   fixture_init(&fixture);

   const uint32_t vector = 0x80000C00u; /* 0x80000000 + 0xC00 */
   const uint32_t handler = 0x80000C80u;
   put32(&fixture, vector, put_branch(vector, handler));
   put32(&fixture, handler + 0x00u, 0x38A00001u); /* li r5, 1 */
   put32(&fixture, handler + 0x04u, 0x3CC08000u); /* lis r6, 0x8000 */
   put32(&fixture, handler + 0x08u, 0x90A62010u); /* stw r5, 0x2010(r6) */
   put32(&fixture, handler + 0x0Cu, 0x4C000064u); /* rfi */

   put32(&fixture, 0x80003100u, 0x44000002u); /* sc */
   put32(&fixture, 0x80003104u, 0x38800022u); /* li r4, 0x22 */
   put32(&fixture, 0x80003108u, 0x3CA08000u); /* lis r5, 0x8000 */
   put32(&fixture, 0x8000310Cu, 0x90852014u); /* stw r4, 0x2014(r5) */
   put32(&fixture, 0x80003110u, 0x48000000u); /* b . */

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_STEP_LIMIT);

   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80002010u, 4, &value));
   WII_CHECK_U32(value, 1u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80002014u, 4, &value));
   WII_CHECK_U32(value, 0x22u);

   fixture_free(&fixture);
}

WII_TEST(supervisor_decrementer_vector)
{
   supervisor_fixture fixture;
   fixture_init(&fixture);

   const uint32_t vector = 0x80000900u; /* 0x80000000 + 0x900 */
   const uint32_t handler = 0x80000980u;
   put32(&fixture, vector, put_branch(vector, handler));
   put32(&fixture, handler + 0x00u, 0x38A00001u); /* li r5, 1 */
   put32(&fixture, handler + 0x04u, 0x3CC08000u); /* lis r6, 0x8000 */
   put32(&fixture, handler + 0x08u, 0x90A62020u); /* stw r5, 0x2020(r6) */
   put32(&fixture, handler + 0x0Cu, 0x38E00064u); /* li r7, 100 */
   put32(&fixture, handler + 0x10u, 0x7CF603A6u); /* mtspr 22 (DEC), r7 */
   put32(&fixture, handler + 0x14u, 0x4C000064u); /* rfi */

   put32(&fixture, 0x80003100u, 0x48000000u); /* b . */

   fixture.cpu.msr = WII_MSR_EE;
   fixture.cpu.dec = 3; /* 3 ticks: 24 instructions */

   WII_CHECK(wii_cpu_run(&fixture.cpu, 40) == WII_HALT_STEP_LIMIT);
   WII_CHECK_U32(fixture.cpu.srr0, 0x80003100u);

   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80002020u, 4, &value));
   WII_CHECK_U32(value, 1u);

   fixture_free(&fixture);
}

WII_TEST(supervisor_unknown_spr_traps)
{
   supervisor_fixture fixture;
   fixture_init(&fixture);

   put_skip_handler(&fixture, 0x80000700u, 0x80000780u, 0x80002030u);

   put32(&fixture, 0x80003100u, 0x7C67FAA6u); /* mfspr r3, 999 (unsupported) */
   put32(&fixture, 0x80003104u, 0x48000000u); /* b . */

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_STEP_LIMIT);

   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80002030u, 4, &value));
   WII_CHECK_U32(value, 1u);

   fixture_free(&fixture);
}

WII_TEST(supervisor_bat_spr_roundtrip)
{
   supervisor_fixture fixture;
   fixture_init(&fixture);

   put32(&fixture, 0x80003100u, 0x3C601234u); /* lis r3, 0x1234 */
   put32(&fixture, 0x80003104u, 0x7C7883A6u); /* mtspr 0x218 (DBAT0U), r3 */
   put32(&fixture, 0x80003108u, 0x7C9882A6u); /* mfspr r4, 0x218 */
   put32(&fixture, 0x8000310Cu, 0x44000002u); /* sc (halt, guest mode off) */

   wii_cpu_set_guest_mode(&fixture.cpu, false);
   WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.dbat[0][0], 0x12340000u);
   WII_CHECK_U32(fixture.cpu.gpr[4], 0x12340000u);

   fixture_free(&fixture);
}

WII_TEST(supervisor_external_irq)
{
   supervisor_fixture fixture;
   fixture_init(&fixture);

   const uint32_t vector = 0x80000500u; /* 0x80000000 + 0x500 */
   const uint32_t handler = 0x80000580u;
   put32(&fixture, vector, put_branch(vector, handler));
   put32(&fixture, handler + 0x00u, 0x38A00001u); /* li r5, 1 */
   put32(&fixture, handler + 0x04u, 0x3CC08000u); /* lis r6, 0x8000 */
   put32(&fixture, handler + 0x08u, 0x90A63000u); /* stw r5, 0x3000(r6) */
   put32(&fixture, handler + 0x0Cu, 0x3CE0CC00u); /* lis r7, 0xCC00 */
   put32(&fixture, handler + 0x10u, 0x38A04000u); /* li r5, 0x4000 */
   put32(&fixture, handler + 0x14u, 0x90A73000u); /* stw r5, 0x3000(r7) */
   put32(&fixture, handler + 0x18u, 0x4C000064u); /* rfi */
   put32(&fixture, 0x80003100u, 0x48000000u);     /* b . */

   wii_irq irq;
   wii_irq_init(&irq);
   irq.mask = WII_IRQ_PI_ACR;
   fixture.memory.mmio = wii_irq_mmio;
   fixture.memory.mmio_ctx = &irq;
   wii_cpu_attach_irq(&fixture.cpu, &irq);
   fixture.cpu.msr = WII_MSR_EE;
   wii_irq_raise(&irq, WII_IRQ_PI_ACR);

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_STEP_LIMIT);

   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80003000u, 4, &value));
   WII_CHECK_U32(value, 1u);
   WII_CHECK_U32(irq.flags, 0u);
   WII_CHECK(!fixture.cpu.in_irq);

   fixture_free(&fixture);
}

WII_TEST(supervisor_decrementer_runs_while_interrupts_disabled)
{
   supervisor_fixture fixture;
   fixture_init(&fixture);

   put32(&fixture, 0x80003100u, 0x48000000u); /* b . */
   fixture.cpu.dec = 2;
   fixture.cpu.msr = 0;

   for (unsigned i = 0; i < 2u * WII_CPU_INSTRUCTIONS_PER_TICK; i++) {
      WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   }
   WII_CHECK_U32(fixture.cpu.dec, 0u);
   WII_CHECK_U32(fixture.cpu.pc, 0x80003100u);
   WII_CHECK(fixture.cpu.dec_pending);

   fixture.cpu.msr = WII_MSR_EE;
   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   WII_CHECK_U32(fixture.cpu.pc, 0x80000900u);
   WII_CHECK_U32(fixture.cpu.srr0, 0x80003100u);
   WII_CHECK(!fixture.cpu.dec_pending);

   fixture_free(&fixture);
}

/* DEC signals when its bit 0 goes from 0 to 1 (750CL user manual,
 * "Decrementer"): counting down past 0, or a write that sets it. The SDK
 * writes 0 for an alarm that is already due. */
WII_TEST(supervisor_decrementer_written_zero_or_negative_fires)
{
   supervisor_fixture fixture;
   fixture_init(&fixture);

   put32(&fixture, 0x80003100u, 0x7CF603A6u); /* mtspr 22 (DEC), r7 */
   put32(&fixture, 0x80003104u, 0x60000000u); /* nop */
   fixture.cpu.msr = WII_MSR_EE;
   fixture.cpu.dec = 1000;
   fixture.cpu.gpr[7] = 0;

   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE); /* mtdec 0 */
   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE); /* the next tick */
   WII_CHECK_U32(fixture.cpu.pc, 0x80000900u);
   WII_CHECK_U32(fixture.cpu.srr0, 0x80003104u);

   fixture.cpu.pc = 0x80003100u;
   fixture.cpu.msr = WII_MSR_EE;
   fixture.cpu.dec = 1000;
   fixture.cpu.gpr[7] = 0xFFFFFF00u;
   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE); /* mtdec -256 */
   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   WII_CHECK_U32(fixture.cpu.pc, 0x80000900u);
   WII_CHECK_U32(fixture.cpu.srr0, 0x80003104u);

   fixture_free(&fixture);
}

WII_TEST(supervisor_exception_clears_and_restores_ri)
{
   supervisor_fixture fixture;
   fixture_init(&fixture);

   put32(&fixture, 0x80003100u, 0x60000000u); /* nop */
   wii_irq irq;
   wii_irq_init(&irq);
   irq.mask = WII_IRQ_PI_ACR;
   wii_cpu_attach_irq(&fixture.cpu, &irq);
   fixture.cpu.msr = WII_MSR_EE | WII_MSR_RI;
   wii_irq_raise(&irq, WII_IRQ_PI_ACR);

   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   WII_CHECK_U32(fixture.cpu.pc, 0x80000500u);
   WII_CHECK((fixture.cpu.msr & (WII_MSR_EE | WII_MSR_RI)) == 0);
   WII_CHECK((fixture.cpu.srr1 & (WII_MSR_EE | WII_MSR_RI)) ==
             (WII_MSR_EE | WII_MSR_RI));

   put32(&fixture, 0x80000500u, 0x4C000064u); /* rfi */
   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   WII_CHECK_U32(fixture.cpu.pc, 0x80003100u);
   WII_CHECK_U32(fixture.cpu.msr, WII_MSR_EE | WII_MSR_RI);

   fixture_free(&fixture);
}

/* Run a trap instruction on r3 and r4; true if it was taken. */
static bool
traps(uint32_t instruction, uint32_t a, uint32_t b)
{
   supervisor_fixture fixture;
   fixture_init(&fixture);
   put32(&fixture, 0x80000700u, 0x48000000u); /* b . */
   put32(&fixture, 0x80003100u, instruction);
   put32(&fixture, 0x80003104u, 0x48000000u); /* b . */
   fixture.cpu.gpr[3] = a;
   fixture.cpu.gpr[4] = b;
   WII_CHECK(wii_cpu_run(&fixture.cpu, 4) == WII_HALT_STEP_LIMIT);
   const bool taken = fixture.cpu.pc == 0x80000700u;
   if (taken) {
      WII_CHECK_U32(fixture.cpu.srr0, 0x80003100u);
      WII_CHECK((fixture.cpu.srr1 & 0x00020000u) != 0); /* SRR1[14]: a trap */
   } else {
      WII_CHECK_U32(fixture.cpu.pc, 0x80003104u);
   }
   fixture_free(&fixture);
   return taken;
}

/* The TO field (bits 6-10): less, greater, equal, less and greater without
 * sign, from its high bit down. */
#define TW(to) (0x7C032008u | (uint32_t) (to) << 21)             /* tw to, r3, r4 */
#define TWI(to, value) (0x0C030000u | (uint32_t) (to) << 21 | (value)) /* twi to, r3, value */

WII_TEST(supervisor_tw_traps_only_when_its_condition_holds)
{
   /* What std::shared_ptr checks its count with: tweq r3, r4. */
   WII_CHECK(!traps(TW(4), 1u, 0x7FFFFFFFu));
   WII_CHECK(traps(TW(4), 0x7FFFFFFFu, 0x7FFFFFFFu));
   /* -1 against 1: less with a sign, greater without. */
   WII_CHECK(traps(TW(16), 0xFFFFFFFFu, 1u) && !traps(TW(16), 1u, 0xFFFFFFFFu));
   WII_CHECK(traps(TW(8), 1u, 0xFFFFFFFFu) && !traps(TW(8), 0xFFFFFFFFu, 1u));
   WII_CHECK(traps(TW(2), 1u, 0xFFFFFFFFu) && !traps(TW(2), 0xFFFFFFFFu, 1u));
   WII_CHECK(traps(TW(1), 0xFFFFFFFFu, 1u) && !traps(TW(1), 1u, 0xFFFFFFFFu));
   WII_CHECK(!traps(TW(27), 5u, 5u) && !traps(TW(0), 1u, 2u));
   WII_CHECK(traps(TW(31), 5u, 5u)); /* trap */
}

WII_TEST(supervisor_twi_compares_with_a_signed_value)
{
   WII_CHECK(traps(TWI(4, 0xFFFFu), 0xFFFFFFFFu, 0u));
   WII_CHECK(!traps(TWI(4, 0xFFFFu), 0x0000FFFFu, 0u));
   WII_CHECK(traps(TWI(16, 0u), 0x80000000u, 0u) && !traps(TWI(16, 0u), 1u, 0u));
   WII_CHECK(traps(TWI(31, 0u), 0u, 0u));
}

/* Run one instruction with MSR[FP] clear; true if it took the exception. */
static bool
fp_unavailable(uint32_t instruction)
{
   supervisor_fixture fixture;
   fixture_init(&fixture);
   put32(&fixture, 0x80003100u, instruction);
   put32(&fixture, 0x80008000u, 0x3F800000u);
   fixture.cpu.gpr[4] = 0x80008000u;
   fixture.cpu.fpr[1] = 5.0;
   fixture.cpu.fpr[2] = 7.0;
   fixture.cpu.msr = WII_MSR_EE | WII_MSR_RI;
   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   const bool taken = fixture.cpu.pc == 0x80000800u;
   if (taken) {
      WII_CHECK_U32(fixture.cpu.srr0, 0x80003100u);
      WII_CHECK_U32(fixture.cpu.srr1, WII_MSR_EE | WII_MSR_RI);
      WII_CHECK_U32(fixture.cpu.msr, 0u);
      WII_CHECK(fixture.cpu.fpr[1] == 5.0 && fixture.cpu.gpr[4] == 0x80008000u);
   } else {
      WII_CHECK_U32(fixture.cpu.pc, 0x80003104u);
   }
   fixture_free(&fixture);
   return taken;
}

/* libogc and the SDK leave MSR[FP] clear after a thread switch and load the
 * thread's FPRs in this exception; without it the threads share them. */
WII_TEST(supervisor_fp_instructions_need_msr_fp)
{
   static const uint32_t fp[] = {
      0xC0240000u, /* lfs f1, 0(r4) */
      0xCC240008u, /* lfdu f1, 8(r4) */
      0xD0240000u, /* stfs f1, 0(r4) */
      0xDC240008u, /* stfdu f1, 8(r4) */
      0x7C20242Eu, /* lfsx f1, 0, r4 */
      0x7C202FAEu, /* stfiwx f1, 0, r5 */
      0xE0240000u, /* psq_l f1, 0(r4), 0, qr0 */
      0xF0240000u, /* psq_st f1, 0(r4), 0, qr0 */
      0xEC21102Au, /* fadds f1, f1, f2 */
      0xFC201090u, /* fmr f1, f2 */
      0xFC011000u, /* fcmpu cr0, f1, f2 */
      0xFC20048Eu, /* mffs f1 */
      0x1021102Au, /* ps_add f1, f1, f2 */
   };
   for (size_t i = 0; i < WII_ARRAY_SIZE(fp); i++) {
      WII_CHECK(fp_unavailable(fp[i]));
   }
   WII_CHECK(!fp_unavailable(0x80640000u)); /* lwz r3, 0(r4) */
   WII_CHECK(!fp_unavailable(0x7C60212Eu)); /* stwx r3, 0, r4 */
   WII_CHECK(!fp_unavailable(0x100027ECu)); /* dcbz_l 0, r4: no FPR */
}

/* An exception turns floating point off, and rfi brings it back. */
WII_TEST(supervisor_exception_disables_floating_point)
{
   supervisor_fixture fixture;
   fixture_init(&fixture);
   WII_CHECK((fixture.cpu.msr & WII_MSR_FP) != 0); /* a program starts with it */
   fixture.cpu.msr = 0x0000F932u; /* EE FP ME FE0 FE1 IR DR RI, and PR */
   put32(&fixture, 0x80003100u, 0x44000002u); /* sc */
   put32(&fixture, 0x80000C00u, 0x4C000064u); /* rfi */
   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   WII_CHECK_U32(fixture.cpu.pc, 0x80000C00u);
   WII_CHECK_U32(fixture.cpu.srr1, 0x0000F932u);
   WII_CHECK_U32(fixture.cpu.msr & 0x0000F900u, 0x00001000u); /* only ME stays */
   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   WII_CHECK_U32(fixture.cpu.msr, 0x0000F932u);
   fixture_free(&fixture);
}
