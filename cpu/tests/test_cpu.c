/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "wii/cpu.h"
#include "wii/dol.h"

typedef struct cpu_fixture
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_cpu cpu;
} cpu_fixture;

static void
fixture_init(cpu_fixture *fixture, const uint32_t *code, size_t count)
{
   fixture->mem1 = calloc(1, 0x100000);
   fixture->mem2 = calloc(1, 0x100000);
   WII_CHECK(fixture->mem1 != NULL);
   WII_CHECK(fixture->mem2 != NULL);
   WII_CHECK(wii_memory_init(&fixture->memory, fixture->mem1, 0x100000,
                             fixture->mem2, 0x100000));

   for (size_t i = 0; i < count; i++) {
      WII_CHECK(wii_mem_write(&fixture->memory, 0x80003100u + (uint32_t) i * 4,
                              4, code[i]));
   }

   wii_cpu_init(&fixture->cpu, &fixture->memory, 0x80003100u);
}

static void
fixture_free(cpu_fixture *fixture)
{
   free(fixture->mem1);
   free(fixture->mem2);
}

static uint64_t
fpr_bits(const wii_cpu *cpu, unsigned reg)
{
   uint64_t bits = 0;
   memcpy(&bits, &cpu->fpr[reg], sizeof(bits));
   return bits;
}

static uint64_t
ps1_bits(const wii_cpu *cpu, unsigned reg)
{
   uint64_t bits = 0;
   memcpy(&bits, &cpu->ps1[reg], sizeof(bits));
   return bits;
}

WII_TEST(cpu_arithmetic_and_store)
{
   const uint32_t code[] = {
      0x38600029u, /* addi r3, r0, 41 */
      0x38630001u, /* addi r3, r3, 1 */
      0x3C808000u, /* lis r4, 0x8000 */
      0x90641000u, /* stw r3, 0x1000(r4) */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[3], 42u);

   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80001000u, 4, &value));
   WII_CHECK_U32(value, 42u);
   WII_CHECK_U32(fixture.cpu.instructions, 5u);

   fixture_free(&fixture);
}

WII_TEST(cpu_counted_loop)
{
   const uint32_t code[] = {
      0x38600000u, /* li r3, 0 */
      0x38800003u, /* li r4, 3 */
      0x38630001u, /* loop: addi r3, r3, 1 */
      0x3884FFFFu, /* addi r4, r4, -1 */
      0x2C040000u, /* cmpwi r4, 0 */
      0x4082FFF4u, /* bne loop */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[3], 3u);
   WII_CHECK_U32(fixture.cpu.gpr[4], 0u);

   fixture_free(&fixture);
}

WII_TEST(cpu_link_register_call)
{
   const uint32_t code[] = {
      0x48000011u, /* bl 0x80003110 */
      0x44000002u, /* sc */
      0x00000000u,
      0x00000000u,
      0x38600007u, /* li r3, 7 */
      0x4E800020u, /* blr */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[3], 7u);
   WII_CHECK_U32(fixture.cpu.lr, 0x80003104u);

   fixture_free(&fixture);
}

WII_TEST(cpu_stack_frame)
{
   const uint32_t code[] = {
      0x3C208000u, /* lis r1, 0x8000 */
      0x38212000u, /* addi r1, r1, 0x2000 */
      0x38600055u, /* li r3, 0x55 */
      0x9421FFF0u, /* stwu r1, -16(r1) */
      0x38600000u, /* li r3, 0 */
      0x80210000u, /* lwz r1, 0(r1) */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 50) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[1], 0x80002000u);
   WII_CHECK_U32(fixture.cpu.gpr[3], 0u);

   uint32_t saved = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80001FF0u, 4, &saved));
   WII_CHECK_U32(saved, 0x80002000u);

   fixture_free(&fixture);
}

WII_TEST(cpu_rotate_and_or)
{
   const uint32_t code[] = {
      0x38600001u, /* li r3, 1 */
      0x54632036u, /* slwi r3, r3, 4 */
      0x7C641B78u, /* mr r4, r3 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[3], 16u);
   WII_CHECK_U32(fixture.cpu.gpr[4], 16u);

   fixture_free(&fixture);
}

WII_TEST(cpu_unimplemented_opcode)
{
   const uint32_t code[] = { 0x00000000u };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_UNIMPLEMENTED);
   WII_CHECK_U32(fixture.cpu.instructions, 1u);

   fixture_free(&fixture);
}

WII_TEST(cpu_memory_fault)
{
   const uint32_t code[] = {
      0x3C607000u, /* lis r3, 0x7000 */
      0x80630000u, /* lwz r3, 0(r3) -> unmapped */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_MEMORY_FAULT);

   fixture_free(&fixture);
}

WII_TEST(cpu_step_limit)
{
   const uint32_t code[] = {
      0x48000000u, /* b . (infinite loop) */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_STEP_LIMIT);
   WII_CHECK_U32(fixture.cpu.instructions, 10u);

   fixture_free(&fixture);
}

WII_TEST(cpu_record_form_negative_results)
{
   const uint32_t code[] = {
      0x3880FFFFu, /* li r4, -1 */
      0x38A00000u, /* li r5, 0 */
      0x7C832B79u, /* or. r3, r4, r5 */
      0x7CA00026u, /* mfcr r5 */
      0x3464FFFFu, /* addic. r3, r4, -1 */
      0x7CC00026u, /* mfcr r6 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK_U32((fixture.cpu.gpr[5] >> 28) & 0xFu, 8u); /* LT, not GT */
   WII_CHECK_U32((fixture.cpu.gpr[6] >> 28) & 0xFu, 8u); /* LT, not GT */
   WII_CHECK_U32(fixture.cpu.gpr[3], 0xFFFFFFFEu);

   fixture_free(&fixture);
}

/* Regression: addic read rA = 0 as the literal 0, as addi does. The
 * architecture reads r0 for addic (only addi, addis and address forms use
 * rA|0); a homebrew game built a pointer with lis r0 / addic r0, r0 and
 * faulted at 0xFFFFB03C. */
WII_TEST(cpu_addic_reads_r0_as_a_register)
{
   const uint32_t code[] = {
      0x3C008033u, /* lis r0, 0x8033 */
      0x3060B03Cu, /* addic r3, r0, -0x4FC4 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[3], 0x8032B03Cu);
   WII_CHECK((fixture.cpu.xer & (1u << 29)) != 0); /* CA: 0x80330000 + 0xFFFFB03C carries */

   fixture_free(&fixture);
}

WII_TEST(cpu_shift_and_carry_edges)
{
   const uint32_t code[] = {
      0x38800001u, /* li r4, 1 */
      0x38A00020u, /* li r5, 32 */
      0x7C832830u, /* slw r3, r4, r5 */
      0x38C0FFF8u, /* li r6, -8 */
      0x7CC7FE70u, /* srawi r7, r6, 31 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[3], 0u);
   WII_CHECK_U32(fixture.cpu.gpr[7], 0xFFFFFFFFu);
   WII_CHECK((fixture.cpu.xer & (1u << 29)) != 0);

   fixture_free(&fixture);
}

WII_TEST(cpu_multiply_overflow_wraps)
{
   const uint32_t code[] = {
      0x3C808000u, /* lis r4, 0x8000 (INT32_MIN) */
      0x38A0FFFFu, /* li r5, -1 */
      0x7C6429D6u, /* mullw r3, r4, r5 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[3], 0x80000000u);

   fixture_free(&fixture);
}

WII_TEST(cpu_divide_overflow_wraps)
{
   const uint32_t code[] = {
      0x3C808000u, /* lis r4, 0x8000 (INT32_MIN) */
      0x38A0FFFFu, /* li r5, -1 */
      0x7C642BD6u, /* divw r3, r4, r5 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[3], 0x80000000u);

   fixture_free(&fixture);
}

WII_TEST(cpu_linked_bclr_uses_previous_lr)
{
   const uint32_t code[] = {
      0x4E800021u, /* bclrl (always) */
      0x44000002u, /* sc: wrong target */
      0x00000000u,
      0x00000000u,
      0x44000002u, /* sc: original LR target */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.lr = 0x80003110u;

   WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.pc, 0x80003114u);
   WII_CHECK_U32(fixture.cpu.lr, 0x80003104u);

   fixture_free(&fixture);
}

/* Flushing a line is how a program shows its texels to GX. */
WII_TEST(cpu_dcbf_and_dcbst_note_the_line_as_written)
{
   const uint32_t code[] = {
      0x3C608000u, /* lis r3, 0x8000 */
      0x60632107u, /* ori r3, r3, 0x2107 */
      0x38801000u, /* li r4, 0x1000 */
      0x7C0018ACu, /* dcbf 0, r3 */
      0x7C03206Cu, /* dcbst r3, r4 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   const uint32_t epoch = wii_mem_next_epoch(&fixture.memory);
   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK(wii_mem_written_since(&fixture.memory, 0x2100u, 32u, epoch));
   WII_CHECK(wii_mem_written_since(&fixture.memory, 0x3100u, 32u, epoch));
   WII_CHECK(!wii_mem_written_since(&fixture.memory, 0x4000u, 32u, epoch));
   fixture_free(&fixture);
}

WII_TEST(cpu_dcbz_zeros_aligned_cache_block)
{
   const uint32_t code[] = {
      0x3C608000u, /* lis r3, 0x8000 */
      0x60632107u, /* ori r3, r3, 0x2107 */
      0x7C0307ECu, /* dcbz r3, r0 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   WII_CHECK(wii_mem_write(&fixture.memory, 0x800020FCu, 4, 0x11223344u));
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80002100u, 4, 0xFFFFFFFFu));
   WII_CHECK(wii_mem_write(&fixture.memory, 0x8000211Cu, 4, 0xFFFFFFFFu));
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80002120u, 4, 0x55667788u));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x800020FCu, 4, &value));
   WII_CHECK_U32(value, 0x11223344u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80002100u, 4, &value));
   WII_CHECK_U32(value, 0u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x8000211Cu, 4, &value));
   WII_CHECK_U32(value, 0u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80002120u, 4, &value));
   WII_CHECK_U32(value, 0x55667788u);

   fixture_free(&fixture);
}

WII_TEST(cpu_floating_load_preserves_displacement)
{
   const uint32_t code[] = {
      0x3C808000u, /* lis r4, 0x8000 */
      0x60842000u, /* ori r4, r4, 0x2000 */
      0xC0640002u, /* lfs f3, 2(r4) */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80002002u, 4, 0x3F800000u));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK(fixture.cpu.fpr[3] == 1.0);

   fixture_free(&fixture);
}

WII_TEST(cpu_conditional_store_checks_reservation_address)
{
   const uint32_t code[] = {
      0x3C808000u, /* lis r4, 0x8000 */
      0x60842000u, /* ori r4, r4, 0x2000 */
      0x7C602028u, /* lwarx r3, 0, r4 */
      0x38A40004u, /* addi r5, r4, 4 */
      0x7C60292Du, /* stwcx. r3, 0, r5 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80002000u, 4, 0x12345678u));
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80002004u, 4, 0xCAFEBABEu));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80002004u, 4, &value));
   WII_CHECK_U32(value, 0xCAFEBABEu);
   WII_CHECK_U32((fixture.cpu.cr >> 28) & 0xFu, 0u);

   fixture_free(&fixture);
}

WII_TEST(cpu_high_multiply_results)
{
   const uint32_t code[] = {
      0x3880FFFFu, /* li r4, -1 */
      0x38A00002u, /* li r5, 2 */
      0x7C642816u, /* mulhwu r3, r4, r5 */
      0x7CC42896u, /* mulhw r6, r4, r5 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[3], 1u);
   WII_CHECK_U32(fixture.cpu.gpr[6], 0xFFFFFFFFu);

   fixture_free(&fixture);
}

WII_TEST(cpu_timebase_writes)
{
   const uint32_t code[] = {
      0x39200000u, /* li r9, 0 */
      0x3C601234u, /* lis r3, 0x1234 */
      0x7D3C43A6u, /* mttbl r9 */
      0x7C7D43A6u, /* mttbu r3 */
      0x38805678u, /* li r4, 0x5678 */
      0x7C9C43A6u, /* mttbl r4 */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   for (unsigned i = 0; i < WII_ARRAY_SIZE(code); i++) {
      WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   }
   WII_CHECK(fixture.cpu.tb == 0x1234000000005678ULL);

   fixture_free(&fixture);
}

WII_TEST(cpu_condition_register_logical_ops)
{
   const uint32_t code[] = {
      0x4C011382u, /* cror 0, 1, 2 */
      0x4CC63182u, /* crxor 6, 6, 6 (crclr) */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.cr = (1u << 30) | (1u << 25); /* CR bits 1 and 6 */

   WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
   WII_CHECK((fixture.cpu.cr & (1u << 31)) != 0); /* CR bit 0 set */
   WII_CHECK((fixture.cpu.cr & (1u << 25)) == 0); /* CR bit 6 cleared */

   fixture_free(&fixture);
}

WII_TEST(cpu_fpscr_raw_bits_and_field_mask)
{
   const uint32_t code[] = {
      0xFDE0158Eu, /* mtfsf 240, f2 */
      0xFC60048Eu, /* mffs f3 */
      0xFC1E158Eu, /* mtfsf 15, f2 */
      0xFC80048Eu, /* mffs f4 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   const uint64_t raw = 0x00000000DEADBEEFULL;
   memcpy(&fixture.cpu.fpr[2], &raw, sizeof(raw));
   fixture.cpu.fpscr = 0x12345678u;

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   /* VX is the summary bit for any raised invalid-operation exception. The
    * low exception field contains several set bits, so mtfsf recomputes it. */
   WII_CHECK_U32(fixture.cpu.fpscr, 0xFEADBEEFu);

   uint64_t high_only = 0;
   uint64_t both_halves = 0;
   memcpy(&high_only, &fixture.cpu.fpr[3], sizeof(high_only));
   memcpy(&both_halves, &fixture.cpu.fpr[4], sizeof(both_halves));
   WII_CHECK(high_only == 0x00000000FEAD5678ULL);
   WII_CHECK(both_halves == 0x00000000FEADBEEFULL);

   fixture_free(&fixture);
}

WII_TEST(cpu_fpu_basic_arithmetic)
{
   const uint32_t code[] = {
      0xFC61102Au, /* fadd f3, f1, f2 */
      0xFC6110B2u, /* fmul f3, f1, f2 */
      0xFC611024u, /* fdiv f3, f1, f2 */
      0xEC61102Au, /* fadds f3, f1, f2 */
      0xEC611028u, /* fsubs f3, f1, f2 */
      0xEC611024u, /* fdivs f3, f1, f2 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.fpr[1] = 6.0;
   fixture.cpu.fpr[2] = 2.0;

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK(fixture.cpu.fpr[3] == 3.0);

   fixture_free(&fixture);
}

WII_TEST(cpu_fpu_multiply_uses_frc)
{
   /* fmul is frA * frC. A poison value in the unused FRB field catches a
    * decoder that reads FRB; that bug squared libogc's GX_SetFog mantissa
    * instead of halving it, looping forever inside GX_Init. */
   const uint32_t code[] = {
      0xFC6100B2u, /* fmul f3, f1, f2 (FRB field = f0) */
      0xEC0002F2u, /* fmuls f0, f0, f11 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.fpr[0] = 3.0;
   fixture.cpu.fpr[1] = 6.0;
   fixture.cpu.fpr[2] = 2.0;
   fixture.cpu.fpr[11] = 0.5;

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK(fixture.cpu.fpr[3] == 12.0);
   WII_CHECK(fixture.cpu.fpr[0] == 1.5);

   fixture_free(&fixture);
}

WII_TEST(cpu_fpu_fused_multiply_add)
{
   const uint32_t code[] = {
      0xFC8118BAu, /* fmadd f4, f1, f2, f3 */
      0xFCA118B8u, /* fmsub f5, f1, f2, f3 */
      0xFCC118BEu, /* fnmadd f6, f1, f2, f3 */
      0xFCE118BCu, /* fnmsub f7, f1, f2, f3 */
      0xED0118BAu, /* fmadds f8, f1, f2, f3 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.fpr[1] = 2.0;
   fixture.cpu.fpr[2] = 3.0;
   fixture.cpu.fpr[3] = 4.0;

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK(fixture.cpu.fpr[4] == 10.0);
   WII_CHECK(fixture.cpu.fpr[5] == 2.0);
   WII_CHECK(fixture.cpu.fpr[6] == -10.0);
   WII_CHECK(fixture.cpu.fpr[7] == -2.0);
   WII_CHECK(fixture.cpu.fpr[8] == 10.0);

   fixture_free(&fixture);
}

WII_TEST(cpu_fpu_compare_sets_cr_fields)
{
   const uint32_t code[] = {
      0xFC811000u, /* fcmpu cr1, f1, f2 */
      0xFD011040u, /* fcmpo cr2, f1, f2 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.fpr[1] = 1.0;
   fixture.cpu.fpr[2] = 2.0;

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK_U32((fixture.cpu.cr >> 24) & 0xFu, 8u); /* CR1: less */
   WII_CHECK_U32((fixture.cpu.cr >> 20) & 0xFu, 8u); /* CR2: less */

   fixture_free(&fixture);
}

WII_TEST(cpu_fpu_unary_and_conversion)
{
   const uint32_t code[] = {
      0xFC600850u, /* fneg f3, f1 */
      0xFC800A10u, /* fabs f4, f1 */
      0xFCC00910u, /* fnabs f6, f1 */
      0xFCE00890u, /* fmr f7, f1 */
      0xFD000818u, /* frsp f8, f1 */
      0xFD20081Cu, /* fctiw f9, f1 */
      0xFD40081Eu, /* fctiwz f10, f1 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.fpr[1] = 2.75;

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK(fixture.cpu.fpr[3] == -2.75);
   WII_CHECK(fixture.cpu.fpr[4] == 2.75);
   WII_CHECK(fixture.cpu.fpr[6] == -2.75);
   WII_CHECK(fixture.cpu.fpr[7] == 2.75);
   WII_CHECK(fixture.cpu.fpr[8] == 2.75);

   uint64_t integer = 0;
   memcpy(&integer, &fixture.cpu.fpr[9], sizeof(integer));
   WII_CHECK_U32((uint32_t) integer, 3u);
   memcpy(&integer, &fixture.cpu.fpr[10], sizeof(integer));
   WII_CHECK_U32((uint32_t) integer, 2u);

   fixture_free(&fixture);
}

WII_TEST(cpu_fpu_fsel_and_estimates)
{
   const uint32_t code[] = {
      0xFCA118AEu, /* fsel f5, f1, f2, f3 */
      0xED602030u, /* fres f11, f4 */
      0xFD802034u, /* frsqrte f12, f4 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.fpr[1] = 1.0;
   fixture.cpu.fpr[2] = 2.0;
   fixture.cpu.fpr[3] = 3.0;
   fixture.cpu.fpr[4] = 4.0;

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   /* fsel selects the third source operand (f2) when f1 is non-negative. */
   WII_CHECK(fixture.cpu.fpr[5] == 2.0);
   WII_CHECK(fpr_bits(&fixture.cpu, 11) == 0x3FCFFF0000000000ull);
   WII_CHECK(fpr_bits(&fixture.cpu, 12) == 0x3FDFFE8000000000ull);

   fixture_free(&fixture);
}

WII_TEST(cpu_fpu_estimates_match_hardware_tables)
{
   const uint32_t code[] = {
      0xED600830u, /* fres f11, f1 */
      0xED801830u, /* fres f12, f3 */
      0xEDA02034u, /* frsqrte f13, f4 */
      0xEDC02834u, /* frsqrte f14, f5 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.fpr[1] = 1.0;
   fixture.cpu.fpr[3] = 3.0;
   fixture.cpu.fpr[4] = 2.0;
   fixture.cpu.fpr[5] = 10.0;

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   /* Expected values come from Dolphin's hardware-verified estimate tables:
    * the results are not exact reciprocals, and the low mantissa bits are
    * significant. */
   WII_CHECK(fpr_bits(&fixture.cpu, 11) == 0x3FEFFF0000000000ull);
   WII_CHECK(fpr_bits(&fixture.cpu, 12) == 0x3FD5550000000000ull);
   WII_CHECK(fpr_bits(&fixture.cpu, 13) == 0x3FE69FA000000000ull);
   WII_CHECK(fpr_bits(&fixture.cpu, 14) == 0x3FD43C8000000000ull);

   fixture_free(&fixture);
}

WII_TEST(cpu_fpu_estimate_special_cases)
{
   const uint32_t code[] = {
      0xEC600830u, /* fres f3, f1: 1 / 0 */
      0xEC801030u, /* fres f4, f2: 1 / -0 */
      0xECA03034u, /* frsqrte f5, f6: sqrt of a negative */
      0xECE00834u, /* frsqrte f7, f1: sqrt of zero */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.fpr[1] = 0.0;
   fixture.cpu.fpr[2] = -0.0;
   fixture.cpu.fpr[6] = -2.0;

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK(isinf(fixture.cpu.fpr[3]) && fixture.cpu.fpr[3] > 0.0);
   WII_CHECK(isinf(fixture.cpu.fpr[4]) && signbit(fixture.cpu.fpr[4]));
   WII_CHECK(isnan(fixture.cpu.fpr[5]));
   WII_CHECK(isinf(fixture.cpu.fpr[7]) && fixture.cpu.fpr[7] > 0.0);
   /* Zero inputs raise ZX; the negative square root raises VXSQRT. No
    * signalling NaN was consumed, so VXSNAN stays clear. */
   WII_CHECK((fixture.cpu.fpscr & 0x04000000u) != 0); /* ZX */
   WII_CHECK((fixture.cpu.fpscr & 0x00000200u) != 0); /* VXSQRT */
   WII_CHECK((fixture.cpu.fpscr & 0x01000000u) == 0); /* VXSNAN */

   fixture_free(&fixture);
}

WII_TEST(cpu_ps_estimates_use_hardware_tables)
{
   const uint32_t code[] = {
      0x11806830u, /* ps_res f12, f13 */
      0x11C07834u, /* ps_rsqrte f14, f15 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.fpr[13] = 1.0;
   fixture.cpu.ps1[13] = 4.0;
   fixture.cpu.fpr[15] = 4.0;
   fixture.cpu.ps1[15] = 1.0;

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK(fpr_bits(&fixture.cpu, 12) == 0x3FEFFF0000000000ull);
   WII_CHECK(ps1_bits(&fixture.cpu, 12) == 0x3FCFFF0000000000ull);
   WII_CHECK(fpr_bits(&fixture.cpu, 14) == 0x3FDFFE8000000000ull);
   WII_CHECK(ps1_bits(&fixture.cpu, 14) == 0x3FEFFE8000000000ull);
   WII_CHECK((fixture.cpu.fpscr & 0x01000000u) == 0); /* VXSNAN */

   fixture_free(&fixture);
}

WII_TEST(cpu_fpu_invalid_operation_flags)
{
   /* inf / inf raises VXIDI. */
   {
      const uint32_t code[] = {0xFC611024u, 0x44000002u};
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = INFINITY;
      fixture.cpu.fpr[2] = INFINITY;
      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(isnan(fixture.cpu.fpr[3]));
      WII_CHECK((fixture.cpu.fpscr & 0x00400000u) != 0); /* VXIDI */
      WII_CHECK((fixture.cpu.fpscr & 0x01000000u) == 0); /* VXSNAN */
      fixture_free(&fixture);
   }

   /* 0 / 0 raises VXZDZ, not VXSNAN. */
   {
      const uint32_t code[] = {0xFC611024u, 0x44000002u};
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 0.0;
      fixture.cpu.fpr[2] = 0.0;
      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(isnan(fixture.cpu.fpr[3]));
      WII_CHECK((fixture.cpu.fpscr & 0x00200000u) != 0); /* VXZDZ */
      WII_CHECK((fixture.cpu.fpscr & 0x01000000u) == 0); /* VXSNAN */
      fixture_free(&fixture);
   }

   /* inf - inf raises VXISI. */
   {
      const uint32_t code[] = {0xFC611028u, 0x44000002u};
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = INFINITY;
      fixture.cpu.fpr[2] = INFINITY;
      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(isnan(fixture.cpu.fpr[3]));
      WII_CHECK((fixture.cpu.fpscr & 0x00800000u) != 0); /* VXISI */
      fixture_free(&fixture);
   }

   /* inf * 0 raises VXIMZ. */
   {
      const uint32_t code[] = {0xFC8501B2u, 0x44000002u}; /* fmul f4, f5, f6 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[5] = INFINITY;
      fixture.cpu.fpr[6] = 0.0;
      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(isnan(fixture.cpu.fpr[4]));
      WII_CHECK((fixture.cpu.fpscr & 0x00100000u) != 0); /* VXIMZ */
      fixture_free(&fixture);
   }

   /* An ordered compare with a quiet NaN raises VXVC, not VXSNAN. */
   {
      const uint32_t code[] = {0xFC011040u, 0x44000002u};
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = NAN;
      fixture.cpu.fpr[2] = 1.0;
      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK((fixture.cpu.fpscr & 0x00080000u) != 0); /* VXVC */
      WII_CHECK((fixture.cpu.fpscr & 0x01000000u) == 0); /* VXSNAN */
      fixture_free(&fixture);
   }
}

WII_TEST(cpu_fpu_division_flags)
{
   const uint32_t code[] = {
      0xFC611024u, /* fdiv f3, f1, f2: 1 / 0 */
      0xFC821024u, /* fdiv f4, f2, f2: 0 / 0 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.fpr[1] = 1.0;
   fixture.cpu.fpr[2] = 0.0;

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK(isinf(fixture.cpu.fpr[3]));
   WII_CHECK(isnan(fixture.cpu.fpr[4]));
   WII_CHECK((fixture.cpu.fpscr & 0x04000000u) != 0); /* ZX */
   WII_CHECK((fixture.cpu.fpscr & 0x20000000u) != 0); /* VX summary */

   fixture_free(&fixture);
}

WII_TEST(cpu_fpu_enabled_exception_traps)
{
   /* ZX enabled and MSR[FE0] set: the divide by zero takes a trap. */
   {
      const uint32_t code[] = {0xFC611024u, 0x44000002u};
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 1.0;
      fixture.cpu.fpr[2] = 0.0;
      fixture.cpu.fpscr = 0x00000010u; /* ZE */
      fixture.cpu.msr = WII_MSR_FP | WII_MSR_FE0;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_TRAP);
      WII_CHECK(isinf(fixture.cpu.fpr[3]));
      WII_CHECK((fixture.cpu.fpscr & 0x04000000u) != 0); /* ZX */
      WII_CHECK((fixture.cpu.fpscr & 0x40000000u) != 0); /* FEX */
      fixture_free(&fixture);
   }

   /* The same exception with MSR's FP exception modes clear stays pending
    * but does not interrupt. */
   {
      const uint32_t code[] = {0xFC611024u, 0x44000002u};
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 1.0;
      fixture.cpu.fpr[2] = 0.0;
      fixture.cpu.fpscr = 0x00000010u; /* ZE */

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK((fixture.cpu.fpscr & 0x40000000u) != 0); /* FEX */
      fixture_free(&fixture);
   }

   /* Without the ZE enable, ZX is set but FEX stays clear. */
   {
      const uint32_t code[] = {0xFC611024u, 0x44000002u};
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 1.0;
      fixture.cpu.fpr[2] = 0.0;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK((fixture.cpu.fpscr & 0x04000000u) != 0); /* ZX */
      WII_CHECK((fixture.cpu.fpscr & 0x40000000u) == 0); /* FEX */
      /* The FPRF for +infinity lands in its field, not over the enable
       * bits. */
      WII_CHECK_U32(fixture.cpu.fpscr & 0x0001F000u, 0x00005000u);
      WII_CHECK((fixture.cpu.fpscr & 0x00000010u) == 0); /* ZE untouched */
      fixture_free(&fixture);
   }
}

WII_TEST(cpu_fpu_rounding_status)
{
   /* Single-precision overflow: a finite double result rounds past the
    * largest single. */
   {
      const uint32_t code[] = {0xECA1102Au, 0x44000002u}; /* fadds f5, f1, f2 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 3e38f;
      fixture.cpu.fpr[2] = 3e38f;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(isinf(fixture.cpu.fpr[5]));
      WII_CHECK((fixture.cpu.fpscr & 0x10000000u) != 0); /* OX */
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) != 0); /* XX */
      fixture_free(&fixture);
   }

   /* Double-precision overflow from finite operands. */
   {
      const uint32_t code[] = {0xFCE1102Au, 0x44000002u}; /* fadd f7, f1, f2 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 1e308;
      fixture.cpu.fpr[2] = 1e308;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(isinf(fixture.cpu.fpr[7]));
      WII_CHECK((fixture.cpu.fpscr & 0x10000000u) != 0); /* OX */
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) != 0); /* XX */
      fixture_free(&fixture);
   }

   /* The `frsp` conversion reports overflow and inexact for a value far
    * above the single range. */
   {
      const uint32_t code[] = {0xFC800818u, 0x44000002u}; /* frsp f4, f1 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 1e300;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(isinf(fixture.cpu.fpr[4]));
      WII_CHECK((fixture.cpu.fpscr & 0x10000000u) != 0); /* OX */
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) != 0); /* XX */
      fixture_free(&fixture);
   }

   /* A single-precision multiply underflows to zero: UX and XX. */
   {
      const uint32_t code[] = {0xECC30132u, 0x44000002u}; /* fmuls f6, f3, f4 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[3] = 1e-30f;
      fixture.cpu.fpr[4] = 1e-30f;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(fixture.cpu.fpr[6] == 0.0);
      WII_CHECK((fixture.cpu.fpscr & 0x08000000u) != 0); /* UX */
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) != 0); /* XX */
      fixture_free(&fixture);
   }

   /* An exactly representable single result sets none of OX, UX or XX. */
   {
      const uint32_t code[] = {0xECC30132u, 0x44000002u}; /* fmuls f6, f3, f4 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[3] = 2.0;
      fixture.cpu.fpr[4] = 4.0;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(fixture.cpu.fpr[6] == 8.0);
      WII_CHECK((fixture.cpu.fpscr & (0x10000000u | 0x08000000u |
                                      0x02000000u)) == 0);
      fixture_free(&fixture);
   }
}

WII_TEST(cpu_ps_rounding_status)
{
   /* Lane 0 overflows and lane 1 is exact: the instruction reports OX|XX
    * once and both lanes are written. */
   {
      const uint32_t code[] = {0x1061102Au, 0x44000002u}; /* ps_add f3, f1, f2 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 3e38f;
      fixture.cpu.ps1[1] = 1.0f;
      fixture.cpu.fpr[2] = 3e38f;
      fixture.cpu.ps1[2] = 2.0f;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(isinf(fixture.cpu.fpr[3]));
      WII_CHECK(fixture.cpu.ps1[3] == 3.0f);
      WII_CHECK((fixture.cpu.fpscr & 0x10000000u) != 0); /* OX */
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) != 0); /* XX */
      fixture_free(&fixture);
   }

   /* A paired-single multiply underflows in both lanes. */
   {
      const uint32_t code[] = {0x10A100B2u, 0x44000002u}; /* ps_mul f5, f1, f2 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 1e-30f;
      fixture.cpu.ps1[1] = 1e-30f;
      fixture.cpu.fpr[2] = 1e-30f;
      fixture.cpu.ps1[2] = 1e-30f;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(fixture.cpu.fpr[5] == 0.0f && fixture.cpu.ps1[5] == 0.0f);
      WII_CHECK((fixture.cpu.fpscr & 0x08000000u) != 0); /* UX */
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) != 0); /* XX */
      fixture_free(&fixture);
   }

   /* A paired-single divide that rounds sets XX but not OX or UX. */
   {
      const uint32_t code[] = {0x10C11024u, 0x44000002u}; /* ps_div f6, f1, f2 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 1.0f;
      fixture.cpu.ps1[1] = 2.0f;
      fixture.cpu.fpr[2] = 3.0f;
      fixture.cpu.ps1[2] = 3.0f;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(fixture.cpu.fpr[6] == (float) (1.0 / 3.0));
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) != 0); /* XX */
      WII_CHECK((fixture.cpu.fpscr & (0x10000000u | 0x08000000u)) == 0);
      fixture_free(&fixture);
   }

   /* An exactly representable paired-single result sets no status. */
   {
      const uint32_t code[] = {0x10A100B2u, 0x44000002u}; /* ps_mul f5, f1, f2 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 2.0f;
      fixture.cpu.ps1[1] = 3.0f;
      fixture.cpu.fpr[2] = 4.0f;
      fixture.cpu.ps1[2] = 5.0f;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(fixture.cpu.fpr[5] == 8.0f && fixture.cpu.ps1[5] == 15.0f);
      WII_CHECK((fixture.cpu.fpscr & (0x10000000u | 0x08000000u |
                                      0x02000000u)) == 0);
      fixture_free(&fixture);
   }
}

WII_TEST(cpu_ps_invalid_operation_flags)
{
   /* 0 / 0 in a lane raises VXZDZ. */
   {
      const uint32_t code[] = {0x10C11024u, 0x44000002u}; /* ps_div f6, f1, f2 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 0.0f;
      fixture.cpu.fpr[2] = 0.0f;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(isnan(fixture.cpu.fpr[6]));
      WII_CHECK((fixture.cpu.fpscr & 0x00200000u) != 0); /* VXZDZ */
      WII_CHECK((fixture.cpu.fpscr & 0x01000000u) == 0); /* VXSNAN */
      fixture_free(&fixture);
   }

   /* infinity * 0 in a lane raises VXIMZ. */
   {
      const uint32_t code[] = {0x10A100B2u, 0x44000002u}; /* ps_mul f5, f1, f2 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = INFINITY;
      fixture.cpu.fpr[2] = 0.0f;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(isnan(fixture.cpu.fpr[5]));
      WII_CHECK((fixture.cpu.fpscr & 0x00100000u) != 0); /* VXIMZ */
      fixture_free(&fixture);
   }

   /* infinity + -infinity in a lane raises VXISI. */
   {
      const uint32_t code[] = {0x1061102Au, 0x44000002u}; /* ps_add f3, f1, f2 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = INFINITY;
      fixture.cpu.fpr[2] = -INFINITY;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(isnan(fixture.cpu.fpr[3]));
      WII_CHECK((fixture.cpu.fpscr & 0x00800000u) != 0); /* VXISI */
      fixture_free(&fixture);
   }
}

WII_TEST(cpu_double_rounding_status)
{
   /* 0.1 + 0.2 is not exact in double: XX. */
   {
      const uint32_t code[] = {0xFCE1102Au, 0x44000002u}; /* fadd f7, f1, f2 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 0.1;
      fixture.cpu.fpr[2] = 0.2;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(fixture.cpu.fpr[7] == 0.1 + 0.2);
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) != 0); /* XX */
      WII_CHECK((fixture.cpu.fpscr & 0x08000000u) == 0); /* UX */
      fixture_free(&fixture);
   }

   /* 0.5 + 0.25 is exact. */
   {
      const uint32_t code[] = {0xFCE1102Au, 0x44000002u}; /* fadd f7, f1, f2 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 0.5;
      fixture.cpu.fpr[2] = 0.25;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(fixture.cpu.fpr[7] == 0.75);
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) == 0); /* XX */
      fixture_free(&fixture);
   }

   /* Subtraction uses the same exact-error test: 1 - 1e-16 is inexact. */
   {
      const uint32_t code[] = {0xFC811028u, 0x44000002u}; /* fsub f4, f1, f2 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 1.0;
      fixture.cpu.fpr[2] = 1e-16;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(fixture.cpu.fpr[4] == 0.9999999999999999);
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) != 0); /* XX */
      fixture_free(&fixture);
   }
   {
      const uint32_t code[] = {0xFC811028u, 0x44000002u}; /* fsub f4, f1, f2 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 0.75;
      fixture.cpu.fpr[2] = 0.25;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(fixture.cpu.fpr[4] == 0.5);
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) == 0); /* XX */
      fixture_free(&fixture);
   }

   /* 0.1 * 0.2 is inexact in double; 2 * 4 is exact. */
   {
      const uint32_t code[] = {0xFC8501B2u, 0x44000002u}; /* fmul f4, f5, f6 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[5] = 0.1;
      fixture.cpu.fpr[6] = 0.2;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) != 0); /* XX */
      fixture_free(&fixture);
   }
   {
      const uint32_t code[] = {0xFC8501B2u, 0x44000002u}; /* fmul f4, f5, f6 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[5] = 2.0;
      fixture.cpu.fpr[6] = 4.0;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(fixture.cpu.fpr[4] == 8.0);
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) == 0); /* XX */
      fixture_free(&fixture);
   }

   /* 1 / 3 is inexact; 4 / 2 is exact. */
   {
      const uint32_t code[] = {0xFC611024u, 0x44000002u}; /* fdiv f3, f1, f2 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 1.0;
      fixture.cpu.fpr[2] = 3.0;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) != 0); /* XX */
      fixture_free(&fixture);
   }
   {
      const uint32_t code[] = {0xFC611024u, 0x44000002u}; /* fdiv f3, f1, f2 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 4.0;
      fixture.cpu.fpr[2] = 2.0;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(fixture.cpu.fpr[3] == 2.0);
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) == 0); /* XX */
      fixture_free(&fixture);
   }

   /* A division underflowing to zero is tiny and inexact. */
   {
      const uint32_t code[] = {0xFC611024u, 0x44000002u}; /* fdiv f3, f1, f2 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 1e-320;
      fixture.cpu.fpr[2] = 1e10;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(fixture.cpu.fpr[3] == 0.0);
      WII_CHECK((fixture.cpu.fpscr & 0x08000000u) != 0); /* UX */
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) != 0); /* XX */
      fixture_free(&fixture);
   }

   /* Fused multiply-add: 0.1 * 0.2 + 0.3 is inexact. */
   {
      const uint32_t code[] = {0xFCE118BAu, 0x44000002u}; /* fmadd f7, f1, f2, f3 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 0.1;
      fixture.cpu.fpr[2] = 0.2;
      fixture.cpu.fpr[3] = 0.3;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) != 0); /* XX */
      fixture_free(&fixture);
   }

   /* Fused multiply-subtract: 1 * 1 - 1e-16 is inexact. */
   {
      const uint32_t code[] = {0xFCE118B8u, 0x44000002u}; /* fmsub f7, f1, f2, f3 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 1.0;
      fixture.cpu.fpr[2] = 1.0;
      fixture.cpu.fpr[3] = 1e-16;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(fixture.cpu.fpr[7] == 1.0 - 1e-16);
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) != 0); /* XX */
      fixture_free(&fixture);
   }

   /* Fused multiply-subtract that is exact sets no status. */
   {
      const uint32_t code[] = {0xFCE118B8u, 0x44000002u}; /* fmsub f7, f1, f2, f3 */
      cpu_fixture fixture;
      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.fpr[1] = 2.0;
      fixture.cpu.fpr[2] = 3.0;
      fixture.cpu.fpr[3] = 4.0;

      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK(fixture.cpu.fpr[7] == 2.0);
      WII_CHECK((fixture.cpu.fpscr & 0x02000000u) == 0); /* XX */
      fixture_free(&fixture);
   }
}

WII_TEST(cpu_fpu_enabled_exception_vector)
{
   const uint32_t code[] = {0xFC611024u, 0x44000002u}; /* fdiv f3, f1, f2 */
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   wii_cpu_set_guest_mode(&fixture.cpu, true);
   fixture.cpu.fpr[1] = 1.0;
   fixture.cpu.fpr[2] = 0.0;
   fixture.cpu.fpscr = 0x00000010u; /* ZE */
   fixture.cpu.msr = WII_MSR_FP | WII_MSR_FE0 | WII_MSR_FE1;
   /* Program exception vector: branch to itself. */
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80000700u, 4, 0x48000000u));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_STEP_LIMIT);
   WII_CHECK_U32(fixture.cpu.pc, 0x80000700u);
   WII_CHECK_U32(fixture.cpu.srr0, 0x80003100u);
   WII_CHECK_U32(fixture.cpu.srr1 & (WII_MSR_FE0 | WII_MSR_FE1),
                 WII_MSR_FE0 | WII_MSR_FE1);
   WII_CHECK_U32(fixture.cpu.exception_count, 1u);

   fixture_free(&fixture);
}

WII_TEST(cpu_string_moves_use_consecutive_registers)
{
   const uint32_t source[] = {0x11223344u, 0x55667788u, 0x99AABBCCu};
   cpu_fixture fixture;
   fixture_init(&fixture, NULL, 0);

   for (unsigned i = 0; i < 3; i++) {
      WII_CHECK(wii_mem_write(&fixture.memory, 0x80000200u + i * 4, 4, source[i]));
   }
   fixture_free(&fixture);

   /* lswi r3, r5, 12 then sc: three full words into r3, r4, r5. */
   const uint32_t load[] = {
      0x3CA08000u, /* lis r5, 0x8000 */
      0x38A50200u, /* addi r5, r5, 0x200 */
      0x7C6564AAu, /* lswi r3, r5, 12 */
      0x44000002u, /* sc */
   };
   fixture_init(&fixture, load, WII_ARRAY_SIZE(load));
   for (unsigned i = 0; i < 3; i++) {
      WII_CHECK(wii_mem_write(&fixture.memory, 0x80000200u + i * 4, 4, source[i]));
   }
   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[3], 0x11223344u);
   WII_CHECK_U32(fixture.cpu.gpr[4], 0x55667788u);
   WII_CHECK_U32(fixture.cpu.gpr[5], 0x99AABBCCu);
   fixture_free(&fixture);

   /* A partial final register takes its bytes from the most significant end. */
   const uint32_t partial[] = {
      0x3CA08000u, 0x38A50200u,
      0x38E00009u, /* li r7, 9 */
      0x7CE103A6u, /* mtxer r7: lswx takes its byte count from XER */
      0x7C602C2Au, /* lswx r3, 0, r5: EA is (RA|0) + RB */
      0x44000002u,
   };
   fixture_init(&fixture, partial, WII_ARRAY_SIZE(partial));
   for (unsigned i = 0; i < 3; i++) {
      WII_CHECK(wii_mem_write(&fixture.memory, 0x80000200u + i * 4, 4, source[i]));
   }
   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[4], 0x55667788u);
   WII_CHECK_U32(fixture.cpu.gpr[5], 0x99000000u);
   fixture_free(&fixture);

   /* stswi r3, r6, 6 writes the top six bytes of r3 and r4. */
   const uint32_t store[] = {
      0x3C63AABBu, 0x6063CCDDu, /* r3 = 0xAABBCCDD */
      0x3C84EEFFu, 0x60840011u, /* r4 = 0xEEFF0011 */
      0x3CC08000u, 0x38C60200u, /* r6 = 0x80000200 */
      0x7C6635AAu,              /* stswi r3, r6, 6 */
      0x44000002u,
   };
   fixture_init(&fixture, store, WII_ARRAY_SIZE(store));
   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   uint32_t word = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80000200u, 4, &word));
   WII_CHECK_U32(word, 0xAABBCCDDu);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80000204u, 2, &word));
   WII_CHECK_U32(word, 0xEEFFu);
   fixture_free(&fixture);
}

WII_TEST(cpu_psq_float_pair_round_trips_without_touching_gprs)
{
   /* Primary opcodes 56 and 60 are psq_l and psq_st on Broadway. libogc's
    * matrix loaders use them; decoding them as string moves once clobbered
    * r12/r13 and crashed GX_Init. */
   const uint32_t code[] = {
      0x3CA08000u, /* lis r5, 0x8000 */
      0x38A50200u, /* addi r5, r5, 0x200 */
      0x39A0002Au, /* li r13, 42 */
      0xE0250000u, /* psq_l f1, 0(r5), 0, qr0 */
      0xF0250008u, /* psq_st f1, 8(r5), 0, qr0 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   uint32_t word = 0;

   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80000200u, 4, 0x3FC00000u)); /* 1.5f */
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80000204u, 4, 0xC0000000u)); /* -2.0f */
   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK(fixture.cpu.fpr[1] == 1.5);
   WII_CHECK(fixture.cpu.ps1[1] == -2.0);
   WII_CHECK_U32(fixture.cpu.gpr[13], 42u);
   WII_CHECK_U32(fixture.cpu.gpr[5], 0x80000200u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80000208u, 4, &word));
   WII_CHECK_U32(word, 0x3FC00000u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x8000020Cu, 4, &word));
   WII_CHECK_U32(word, 0xC0000000u);
   fixture_free(&fixture);
}

WII_TEST(cpu_ps_moves_merges_and_select_leave_the_fpscr_alone)
{
   const uint32_t code[] = {
      0x10601090u, /* ps_mr f3, f2 */
      0x10801050u, /* ps_neg f4, f2 */
      0x10A01210u, /* ps_abs f5, f2 */
      0x10C01110u, /* ps_nabs f6, f2 */
      0x10E11420u, /* ps_merge00 f7, f1, f2 */
      0x11011460u, /* ps_merge01 f8, f1, f2 */
      0x112114A0u, /* ps_merge10 f9, f1, f2 */
      0x114114E0u, /* ps_merge11 f10, f1, f2 */
      0x116110AEu, /* ps_sel f11, f1, f2, f2 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;

   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.fpr[1] = 1.0;
   fixture.cpu.ps1[1] = -1.0;
   fixture.cpu.fpr[2] = -2.0;
   fixture.cpu.ps1[2] = 3.0;
   fixture.cpu.fpscr = 0x00005000u; /* FPRF: +infinity, which no result is */
   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK(fixture.cpu.fpr[10] == -1.0);
   WII_CHECK_U32(fixture.cpu.fpscr, 0x00005000u);
   fixture_free(&fixture);
}

WII_TEST(cpu_psq_indexed_forms_take_w_and_i_from_the_word)
{
   /* X form: W is bit 21 and I bits 22-24, above the six-bit opcode. */
   const uint32_t code[] = {
      0x10242C8Cu, /* psq_lx f1, r4, r5, 1, qr1 */
      0x1024308Eu, /* psq_stx f1, r4, r6, 0, qr1 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   uint32_t word = 0;

   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.spr_high[1] = 0x00070007u; /* load and store s16 */
   fixture.cpu.gpr[4] = 0x80000200u;
   fixture.cpu.gpr[5] = 0;
   fixture.cpu.gpr[6] = 8;
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80000200u, 4, 0xFFFE0005u));
   WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
   WII_CHECK(fixture.cpu.fpr[1] == -2.0);
   WII_CHECK(fixture.cpu.ps1[1] == 1.0);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80000208u, 4, &word));
   WII_CHECK_U32(word, 0xFFFE0001u);
   fixture_free(&fixture);
}

WII_TEST(cpu_single_results_fill_both_paired_slots)
{
   /* libogc's rotation matrices make 0.0 with fsubs and store it with a
    * two-element psq_st; a stale ps1 slanted every picture Wii-Tac-Toe drew.
    * Single-precision results go to ps0 and ps1; moves, double-precision
    * results and frsqrte leave ps1 alone. */
   const uint32_t code[] = {
      0xEC611028u, /* fsubs f3, f1, f2 */
      0xEC81102Au, /* fadds f4, f1, f2 */
      0xECA100B2u, /* fmuls f5, f1, f2 */
      0xECC11024u, /* fdivs f6, f1, f2 */
      0xECE108BAu, /* fmadds f7, f1, f2, f1 */
      0xED001030u, /* fres f8, f2 */
      0xFD200818u, /* frsp f9, f1 */
      0xFD400890u, /* fmr f10, f1 */
      0xFD600850u, /* fneg f11, f1 */
      0xFD81102Au, /* fadd f12, f1, f2 */
      0xFDA01034u, /* frsqrte f13, f2 */
      0x44000002u, /* sc */
   };
   const double expected[] = { 4.0, 8.0, 12.0, 3.0, 18.0 };
   cpu_fixture fixture;

   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   for (unsigned reg = 0; reg < 32; reg++) {
      fixture.cpu.ps1[reg] = 99.0;
   }
   fixture.cpu.fpr[1] = 6.0;
   fixture.cpu.fpr[2] = 2.0;
   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   for (unsigned i = 0; i < WII_ARRAY_SIZE(expected); i++) {
      WII_CHECK(fixture.cpu.fpr[3 + i] == expected[i]);
      WII_CHECK(fixture.cpu.ps1[3 + i] == expected[i]);
   }
   WII_CHECK(ps1_bits(&fixture.cpu, 8) == fpr_bits(&fixture.cpu, 8));
   WII_CHECK(fixture.cpu.fpr[9] == 6.0 && fixture.cpu.ps1[9] == 6.0);
   for (unsigned reg = 10; reg <= 13; reg++) {
      WII_CHECK(fixture.cpu.ps1[reg] == 99.0);
   }
   fixture_free(&fixture);
}

WII_TEST(cpu_psq_quantizes_through_gqr_with_update_forms)
{
   /* GQR1: load s16 with scale 8, store u8 with scale 4. */
   const uint32_t code[] = {
      0x3C800807u, /* lis r4, 0x0807 */
      0x60840404u, /* ori r4, r4, 0x0404 */
      0x7C91E3A6u, /* mtspr GQR1, r4 */
      0x3CA08000u, /* lis r5, 0x8000 */
      0x38A50200u, /* addi r5, r5, 0x200 */
      0xE0451010u, /* psq_l f2, 16(r5), 0, qr1 */
      0xF4451FFCu, /* psq_stu f2, -4(r5), 0, qr1 */
      0xE4659010u, /* psq_lu f3, 16(r5), 1, qr1 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   uint32_t word = 0;

   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   WII_CHECK(wii_mem_write(&fixture.memory, 0x8000020Cu, 2, 0xFE00u)); /* -512 */
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80000210u, 2, 0x0100u)); /* 256 */
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80000212u, 2, 0xFF00u)); /* -256 */
   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.spr_high[1], 0x08070404u);
   /* s16 / 2^8 */
   WII_CHECK(fixture.cpu.fpr[2] == 1.0);
   WII_CHECK(fixture.cpu.ps1[2] == -1.0);
   /* u8 store: 1.0 * 2^4 = 16, and -1.0 saturates to 0. */
   WII_CHECK(wii_mem_read(&fixture.memory, 0x800001FCu, 2, &word));
   WII_CHECK_U32(word, 0x1000u);
   /* psq_lu from the updated base; W=1 loads one element and sets ps1 to 1. */
   WII_CHECK_U32(fixture.cpu.gpr[5], 0x8000020Cu);
   WII_CHECK(fixture.cpu.fpr[3] == -2.0);
   WII_CHECK(fixture.cpu.ps1[3] == 1.0);
   fixture_free(&fixture);
}

WII_TEST(cpu_xo_arithmetic_record_forms_set_cr0)
{
   /* newlib's printf ends each literal run with subf. and skips the copy when
    * CR0 says zero; XO-form arithmetic that ignored Rc made snprintf drop
    * every literal, e.g. "/dev/usb/oh1/%x/%x" became "57e305". */
   const uint32_t code[] = {
      0x3AE00014u, /* li r23, 20 */
      0x3BA00007u, /* li r29, 7 */
      0x7FDDB851u, /* subf. r30, r29, r23 -> 13 */
      0x7D400026u, /* mfcr r10 */
      0x3880FFFBu, /* li r4, -5 */
      0x38A00005u, /* li r5, 5 */
      0x7C642A15u, /* add. r3, r4, r5 -> 0 */
      0x7D600026u, /* mfcr r11 */
      0x38E00003u, /* li r7, 3 */
      0x7CC700D1u, /* neg. r6, r7 -> -3 */
      0x7D800026u, /* mfcr r12 */
      0x7D0429D7u, /* mullw. r8, r4, r5 -> -25 */
      0x7DC00026u, /* mfcr r14 */
      0x7D242850u, /* subf r9, r4, r5 (no Rc) leaves CR0 alone */
      0x7DE00026u, /* mfcr r15 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[30], 13u);
   WII_CHECK_U32(fixture.cpu.gpr[10] >> 28, 0x4u); /* GT */
   WII_CHECK_U32(fixture.cpu.gpr[3], 0u);
   WII_CHECK_U32(fixture.cpu.gpr[11] >> 28, 0x2u); /* EQ */
   WII_CHECK_U32(fixture.cpu.gpr[6], 0xFFFFFFFDu);
   WII_CHECK_U32(fixture.cpu.gpr[12] >> 28, 0x8u); /* LT */
   WII_CHECK_U32(fixture.cpu.gpr[8], 0xFFFFFFE7u);
   WII_CHECK_U32(fixture.cpu.gpr[14] >> 28, 0x8u); /* LT */
   WII_CHECK_U32(fixture.cpu.gpr[9], 10u);
   WII_CHECK_U32(fixture.cpu.gpr[15], fixture.cpu.gpr[14]);

   fixture_free(&fixture);
}

WII_TEST(cpu_byte_reversed_loads_and_stores)
{
   /* libogc's USB layer writes little-endian wValue/wIndex/wLength with
    * sthbrx; the other three complete the family. */
   const uint32_t code[] = {
      0x7C602D2Cu, /* stwbrx r3, 0, r5 */
      0x7C85372Cu, /* sthbrx r4, r5, r6 */
      0x7CE02C2Cu, /* lwbrx r7, 0, r5 */
      0x7D05362Cu, /* lhbrx r8, r5, r6 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   uint32_t word = 0;

   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.gpr[3] = 0x11223344u;
   fixture.cpu.gpr[4] = 0xFFFFAABBu; /* only the low halfword is stored */
   fixture.cpu.gpr[5] = 0x80000200u;
   fixture.cpu.gpr[6] = 8u;

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80000200u, 4, &word));
   WII_CHECK_U32(word, 0x44332211u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80000208u, 2, &word));
   WII_CHECK_U32(word, 0xBBAAu);
   WII_CHECK_U32(fixture.cpu.gpr[7], 0x11223344u);
   WII_CHECK_U32(fixture.cpu.gpr[8], 0x0000AABBu);

   fixture_free(&fixture);
}

WII_TEST(cpu_stfiwx_stores_register_bits_unconverted)
{
   const uint32_t code[] = {
      0x3C808000u, /* lis r4, 0x8000 */
      0x38840200u, /* addi r4, r4, 0x200 */
      0x7CA407AEu, /* stfiwx f5, r4, r0 */
      0x44000002u,
   };
   cpu_fixture fixture;
   uint64_t bits = 0x3FF80000DEADBEEFull;
   uint32_t word = 0;

   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   memcpy(&fixture.cpu.fpr[5], &bits, sizeof(bits));
   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80000200u, 4, &word));
   WII_CHECK_U32(word, 0xDEADBEEFu);
   fixture_free(&fixture);
}

WII_TEST(cpu_addze_extsh_and_stwux)
{
   const uint32_t code[] = {
      0x3C608000u,              /* lis r3, 0x8000 */
      0x60638000u,              /* ori r3, r3, 0x8000: r3 = 0x80008000 */
      0x7C640734u, /* extsh r4, r3 -> 0xFFFF8000 */
      0x60635678u,              /* ori r3, r3, 0x5678 -> 0x8000D678 */
      0x3CA08000u,              /* lis r5, 0x8000 */
      0x38C00200u,              /* li r6, 0x200 */
      0x7C65316Eu, /* stwux r3, r5, r6 */
      0x38600005u,              /* li r3, 5 */
      0x7C630194u, /* addze r3, r3: adds XER[CA] */
      0x44000002u,
   };
   cpu_fixture fixture;
   uint32_t word = 0;

   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.xer = 1u << 29;
   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[3], 6u);
   WII_CHECK_U32(fixture.cpu.gpr[4], 0xFFFF8000u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80000200u, 4, &word));
   WII_CHECK_U32(word, 0x8000D678u);
   WII_CHECK_U32(fixture.cpu.gpr[5], 0x80000200u);
   fixture_free(&fixture);
}

/* addze, addme, subfze and subfme take their operand from rA, not rD
 * (750CL manual, chapter 12): rD = (rA) + CA, (rA) + CA - 1, ~(rA) + CA and
 * ~(rA) + CA - 1. Encodings: 31 << 26 | rD << 21 | rA << 16 | XO << 1, with
 * XO 202, 234, 200 and 232. Here rD = r6 holds unrelated data and rA = r8. */
WII_TEST(cpu_add_extended_zero_forms_read_ra)
{
   static const struct
   {
      uint32_t instruction;
      uint32_t result;
      bool carry;
   } cases[] = {
      { 0x7CC80194u, 0x00000029u, false }, /* addze r6, r8 */
      { 0x7CC801D4u, 0x00000028u, true },  /* addme r6, r8 */
      { 0x7CC80190u, 0xFFFFFFD8u, false }, /* subfze r6, r8 */
      { 0x7CC801D0u, 0xFFFFFFD7u, true },  /* subfme r6, r8 */
   };

   for (size_t i = 0; i < WII_ARRAY_SIZE(cases); i++) {
      const uint32_t code[] = { cases[i].instruction, 0x44000002u };
      cpu_fixture fixture;

      fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
      fixture.cpu.gpr[6] = 0x04000280u;
      fixture.cpu.gpr[8] = 0x28u;
      fixture.cpu.xer = 1u << 29;
      WII_CHECK(wii_cpu_run(&fixture.cpu, 10) == WII_HALT_SC);
      WII_CHECK_U32(fixture.cpu.gpr[6], cases[i].result);
      WII_CHECK_U32(fixture.cpu.gpr[8], 0x28u);
      WII_CHECK(((fixture.cpu.xer >> 29) & 1u) == (cases[i].carry ? 1u : 0u));
      fixture_free(&fixture);
   }
}

/* The X-form update loads and stores (opcode 31): EA = (rA) + (rB), then
 * rA = EA. Encodings are opcode 31 << 26 | rD/rS << 21 | rA << 16 | rB << 11
 * | XO << 1, with XO 55 lwzux, 119 lbzux, 311 lhzux, 375 lhaux, 247 stbux
 * and 439 sthux (PowerPC 750CL manual, chapter 12). */
WII_TEST(cpu_update_indexed_loads_and_stores)
{
   const uint32_t code[] = {
      0x3860005Au, /* li r3, 0x5A */
      0x38801234u, /* li r4, 0x1234 */
      0x3CA08000u, /* lis r5, 0x8000 */
      0x60A50100u, /* ori r5, r5, 0x100 */
      0x38C00100u, /* li r6, 0x100 */
      0x7CE5306Eu, /* lwzux r7, r5, r6: 0x80000200 */
      0x38C00001u, /* li r6, 1 */
      0x7D0530EEu, /* lbzux r8, r5, r6: 0x80000201 */
      0x7D25326Eu, /* lhzux r9, r5, r6: 0x80000202 */
      0x38C0FFFEu, /* li r6, -2 */
      0x7D4532EEu, /* lhaux r10, r5, r6: 0x80000200 */
      0x38C00010u, /* li r6, 0x10 */
      0x7C6531EEu, /* stbux r3, r5, r6: 0x80000210 */
      0x38C00002u, /* li r6, 2 */
      0x7C85336Eu, /* sthux r4, r5, r6: 0x80000212 */
      0x44000002u,
   };
   cpu_fixture fixture;
   uint32_t word = 0;

   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80000200u, 4, 0x8081A2B3u));
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80000210u, 4, 0u));
   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[7], 0x8081A2B3u);
   WII_CHECK_U32(fixture.cpu.gpr[8], 0x81u);
   WII_CHECK_U32(fixture.cpu.gpr[9], 0xA2B3u);
   WII_CHECK_U32(fixture.cpu.gpr[10], 0xFFFF8081u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80000210u, 4, &word));
   WII_CHECK_U32(word, 0x5A001234u);
   WII_CHECK_U32(fixture.cpu.gpr[5], 0x80000212u);
   fixture_free(&fixture);
}

/* A divide by zero is not an exception on the 750CL: the architecture leaves
 * rD undefined and execution continues. SDK code reaches it (font setup with
 * an empty font), so it must not stop the guest. XO 491 divw, 459 divwu. */
WII_TEST(cpu_divide_by_zero_continues)
{
   const uint32_t code[] = {
      0x38600007u, /* li r3, 7 */
      0x38E0FFF9u, /* li r7, -7 */
      0x38800000u, /* li r4, 0 */
      0x7CA323D6u, /* divw r5, r3, r4 */
      0x7CC723D6u, /* divw r6, r7, r4 */
      0x7D032396u, /* divwu r8, r3, r4 */
      0x44000002u,
   };
   cpu_fixture fixture;

   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.gpr[5] = fixture.cpu.gpr[6] = fixture.cpu.gpr[8] = 0x12345678u;
   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[5], 0u);
   WII_CHECK_U32(fixture.cpu.gpr[6], 0xFFFFFFFFu);
   WII_CHECK_U32(fixture.cpu.gpr[8], 0u);
   fixture_free(&fixture);
}

WII_TEST(cpu_paired_single_arithmetic)
{
   const uint32_t code[] = {
      0x1022182Au, /* ps_add f1, f2, f3 */
      0x10853028u, /* ps_sub f4, f5, f6 */
      0x10E80272u, /* ps_mul f7, f8, f9 */
      0x114B6024u, /* ps_div f10, f11, f12 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.fpr[2] = 1.0; fixture.cpu.ps1[2] = 2.0;
   fixture.cpu.fpr[3] = 3.0; fixture.cpu.ps1[3] = 4.0;
   fixture.cpu.fpr[5] = 5.0; fixture.cpu.ps1[5] = 6.0;
   fixture.cpu.fpr[6] = 1.0; fixture.cpu.ps1[6] = 2.0;
   fixture.cpu.fpr[8] = 2.0; fixture.cpu.ps1[8] = 3.0;
   fixture.cpu.fpr[9] = 4.0; fixture.cpu.ps1[9] = 5.0;
   fixture.cpu.fpr[11] = 8.0; fixture.cpu.ps1[11] = 9.0;
   fixture.cpu.fpr[12] = 2.0; fixture.cpu.ps1[12] = 3.0;

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK(fixture.cpu.fpr[1] == 4.0 && fixture.cpu.ps1[1] == 6.0);
   WII_CHECK(fixture.cpu.fpr[4] == 4.0 && fixture.cpu.ps1[4] == 4.0);
   WII_CHECK(fixture.cpu.fpr[7] == 8.0 && fixture.cpu.ps1[7] == 15.0);
   WII_CHECK(fixture.cpu.fpr[10] == 4.0 && fixture.cpu.ps1[10] == 3.0);
   fixture_free(&fixture);
}

WII_TEST(cpu_paired_single_fused_and_sum)
{
   const uint32_t code[] = {
      0x1274B57Au, /* ps_madd f19, f20, f21, f22 */
      0x12F8D65Cu, /* ps_madds0 f23, f24, f25, f26 */
      0x137CF75Eu, /* ps_madds1 f27, f28, f29, f30 */
      0x100118B8u, /* ps_msub f0, f1, f2, f3 */
      0x10853994u, /* ps_sum0 f4, f5, f6, f7 */
      0x11095A96u, /* ps_sum1 f8, f9, f10, f11 */
      0x44000002u,
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.fpr[20] = 2.0; fixture.cpu.ps1[20] = 3.0;
   fixture.cpu.fpr[21] = 4.0; fixture.cpu.ps1[21] = 5.0;
   fixture.cpu.fpr[22] = 1.0; fixture.cpu.ps1[22] = 1.0;
   fixture.cpu.fpr[24] = 2.0; fixture.cpu.ps1[24] = 3.0;
   fixture.cpu.fpr[25] = 4.0; fixture.cpu.ps1[25] = 5.0;
   fixture.cpu.fpr[26] = 1.0; fixture.cpu.ps1[26] = 2.0;
   fixture.cpu.fpr[28] = 2.0; fixture.cpu.ps1[28] = 3.0;
   fixture.cpu.fpr[29] = 4.0; fixture.cpu.ps1[29] = 5.0;
   fixture.cpu.fpr[30] = 1.0; fixture.cpu.ps1[30] = 2.0;
   fixture.cpu.fpr[1] = 2.0; fixture.cpu.ps1[1] = 3.0;
   fixture.cpu.fpr[2] = 4.0; fixture.cpu.ps1[2] = 5.0;
   fixture.cpu.fpr[3] = 1.0; fixture.cpu.ps1[3] = 1.0;
   fixture.cpu.fpr[5] = 2.0; fixture.cpu.ps1[5] = 3.0;
   fixture.cpu.fpr[6] = 4.0; fixture.cpu.ps1[6] = 5.0;
   fixture.cpu.fpr[7] = 7.0; fixture.cpu.ps1[7] = 8.0;
   fixture.cpu.fpr[9] = 2.0; fixture.cpu.ps1[9] = 3.0;
   fixture.cpu.fpr[10] = 4.0; fixture.cpu.ps1[10] = 5.0;
   fixture.cpu.fpr[11] = 7.0; fixture.cpu.ps1[11] = 8.0;

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK(fixture.cpu.fpr[19] == 9.0 && fixture.cpu.ps1[19] == 16.0);
   WII_CHECK(fixture.cpu.fpr[23] == 9.0 && fixture.cpu.ps1[23] == 14.0);
   WII_CHECK(fixture.cpu.fpr[27] == 11.0 && fixture.cpu.ps1[27] == 17.0);
   WII_CHECK(fixture.cpu.fpr[0] == 7.0 && fixture.cpu.ps1[0] == 14.0);
   WII_CHECK(fixture.cpu.fpr[4] == 10.0 && fixture.cpu.ps1[4] == 5.0);
   WII_CHECK(fixture.cpu.fpr[8] == 4.0 && fixture.cpu.ps1[8] == 10.0);
   fixture_free(&fixture);
}

WII_TEST(cpu_paired_single_merges_unary_and_compare)
{
   const uint32_t code[] = {
      0x118D7420u, /* ps_merge00 f12, f13, f14 */
      0x11F08C60u, /* ps_merge01 f15, f16, f17 */
      0x1253A4A0u, /* ps_merge10 f18, f19, f20 */
      0x12B6BCE0u, /* ps_merge11 f21, f22, f23 */
      0x1300C850u, /* ps_neg f24, f25 */
      0x1340DA10u, /* ps_abs f26, f27 */
      0x1380E910u, /* ps_nabs f28, f29 */
      0x13C0F890u, /* ps_mr f30, f31 */
      0x10842800u, /* ps_cmpu0 cr1, f4, f5 */
      0x11063880u, /* ps_cmpu1 cr2, f6, f7 */
      0x11884840u, /* ps_cmpo0 cr3, f8, f9 */
      0x120A58C0u, /* ps_cmpo1 cr4, f10, f11 */
      0x44000002u,
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.fpr[13] = 1.0; fixture.cpu.ps1[13] = 2.0;
   fixture.cpu.fpr[14] = 3.0; fixture.cpu.ps1[14] = 4.0;
   fixture.cpu.fpr[16] = 5.0; fixture.cpu.ps1[16] = 6.0;
   fixture.cpu.fpr[17] = 7.0; fixture.cpu.ps1[17] = 8.0;
   fixture.cpu.fpr[19] = 9.0; fixture.cpu.ps1[19] = 10.0;
   fixture.cpu.fpr[20] = 11.0; fixture.cpu.ps1[20] = 12.0;
   fixture.cpu.fpr[22] = 13.0; fixture.cpu.ps1[22] = 14.0;
   fixture.cpu.fpr[23] = 15.0; fixture.cpu.ps1[23] = 16.0;
   fixture.cpu.fpr[25] = 1.0; fixture.cpu.ps1[25] = -2.0;
   fixture.cpu.fpr[27] = 1.0; fixture.cpu.ps1[27] = -2.0;
   fixture.cpu.fpr[29] = 1.0; fixture.cpu.ps1[29] = -2.0;
   fixture.cpu.fpr[31] = 5.0; fixture.cpu.ps1[31] = 6.0;
   fixture.cpu.fpr[4] = 1.0; fixture.cpu.ps1[4] = 1.0;
   fixture.cpu.fpr[5] = 2.0; fixture.cpu.ps1[5] = 2.0;
   fixture.cpu.fpr[6] = 3.0; fixture.cpu.ps1[6] = 3.0;
   fixture.cpu.fpr[7] = 2.0; fixture.cpu.ps1[7] = 2.0;
   fixture.cpu.fpr[8] = 5.0; fixture.cpu.ps1[8] = 5.0;
   fixture.cpu.fpr[9] = 4.0; fixture.cpu.ps1[9] = 4.0;
   fixture.cpu.fpr[10] = 7.0; fixture.cpu.ps1[10] = 7.0;
   fixture.cpu.fpr[11] = 6.0; fixture.cpu.ps1[11] = 6.0;

   WII_CHECK(wii_cpu_run(&fixture.cpu, 20) == WII_HALT_SC);
   WII_CHECK(fixture.cpu.fpr[12] == 1.0 && fixture.cpu.ps1[12] == 3.0);
   WII_CHECK(fixture.cpu.fpr[15] == 5.0 && fixture.cpu.ps1[15] == 8.0);
   WII_CHECK(fixture.cpu.fpr[18] == 10.0 && fixture.cpu.ps1[18] == 11.0);
   WII_CHECK(fixture.cpu.fpr[21] == 14.0 && fixture.cpu.ps1[21] == 16.0);
   WII_CHECK(fixture.cpu.fpr[24] == -1.0 && fixture.cpu.ps1[24] == 2.0);
   WII_CHECK(fixture.cpu.fpr[26] == 1.0 && fixture.cpu.ps1[26] == 2.0);
   WII_CHECK(fixture.cpu.fpr[28] == -1.0 && fixture.cpu.ps1[28] == -2.0);
   WII_CHECK(fixture.cpu.fpr[30] == 5.0 && fixture.cpu.ps1[30] == 6.0);
   WII_CHECK_U32((fixture.cpu.cr >> 24) & 0xFu, 8u);
   WII_CHECK_U32((fixture.cpu.cr >> 20) & 0xFu, 4u);
   WII_CHECK_U32((fixture.cpu.cr >> 16) & 0xFu, 4u);
   WII_CHECK_U32((fixture.cpu.cr >> 12) & 0xFu, 4u);
   fixture_free(&fixture);
}

WII_TEST(cpu_paired_single_select_estimates_and_indexed_load)
{
   const uint32_t code[] = {
      0x100118AEu, /* ps_sel f0, f1, f2, f3 */
      0x11806830u, /* ps_res f12, f13 */
      0x11C07834u, /* ps_rsqrte f14, f15 */
      0x3C608000u, /* lis r3, 0x8000 */
      0x38630200u, /* addi r3, r3, 0x200 */
      0x38800008u, /* li r4, 8 */
      0x1203200Cu, /* psq_lx f16, r3, r4, 0, 0 */
      0x1243204Cu, /* psq_lux f18, r3, r4, 0, 0 */
      0x1263204Eu, /* psq_stux f19, r3, r4, 0, 0 */
      0x44000002u,
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   fixture.cpu.fpr[1] = 1.0; fixture.cpu.ps1[1] = -1.0;
   fixture.cpu.fpr[2] = 10.0; fixture.cpu.ps1[2] = 20.0;
   fixture.cpu.fpr[3] = 30.0; fixture.cpu.ps1[3] = 40.0;
   fixture.cpu.fpr[13] = 4.0; fixture.cpu.ps1[13] = 8.0;
   fixture.cpu.fpr[15] = 4.0; fixture.cpu.ps1[15] = 16.0;
   fixture.cpu.fpr[19] = 3.0; fixture.cpu.ps1[19] = 4.0;
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80000208u, 4, 0x3FC00000u));
   WII_CHECK(wii_mem_write(&fixture.memory, 0x8000020Cu, 4, 0xC0000000u));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 30) == WII_HALT_SC);
   WII_CHECK(fixture.cpu.fpr[0] == 10.0 && fixture.cpu.ps1[0] == 40.0);
   WII_CHECK(fpr_bits(&fixture.cpu, 12) == 0x3FCFFF0000000000ull &&
             ps1_bits(&fixture.cpu, 12) == 0x3FBFFF0000000000ull);
   WII_CHECK(fpr_bits(&fixture.cpu, 14) == 0x3FDFFE8000000000ull &&
             ps1_bits(&fixture.cpu, 14) == 0x3FCFFE8000000000ull);
   WII_CHECK(fixture.cpu.fpr[16] == 1.5 && fixture.cpu.ps1[16] == -2.0);
   WII_CHECK(fixture.cpu.fpr[18] == 1.5 && fixture.cpu.ps1[18] == -2.0);
   WII_CHECK_U32(fixture.cpu.gpr[3], 0x80000210u);
   uint32_t word = 0;
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80000210u, 4, &word));
   WII_CHECK_U32(word, 0x40400000u);
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80000214u, 4, &word));
   WII_CHECK_U32(word, 0x40800000u);
   fixture_free(&fixture);
}

WII_TEST(cpu_eqv_and_orc)
{
   /* X-form (31 << 26 | rS << 21 | rA << 16 | rB << 11 | XO << 1 | Rc);
    * eqv is XO 284, orc is XO 412. gcc emits eqv in table-driven CRC loops. */
   const uint32_t code[] = {
      0x38800F0Fu, /* li r4, 0x0F0F */
      0x38A000FFu, /* li r5, 0x00FF */
      0x7C832A38u, /* eqv r3, r4, r5 -> ~(r4 ^ r5) */
      0x7C862239u, /* eqv. r6, r4, r4 -> all ones, CR0 LT */
      0x7D400026u, /* mfcr r10 */
      0x7C872B38u, /* orc r7, r4, r5 -> r4 | ~r5 */
      0x7CA82B39u, /* orc. r8, r5, r5 -> all ones, CR0 LT */
      0x7D600026u, /* mfcr r11 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.unsupported_count, 0u);
   WII_CHECK_U32(fixture.cpu.gpr[3], 0xFFFFF00Fu);
   WII_CHECK_U32(fixture.cpu.gpr[6], 0xFFFFFFFFu);
   WII_CHECK_U32(fixture.cpu.gpr[10] >> 28, 0x8u);
   WII_CHECK_U32(fixture.cpu.gpr[7], 0xFFFFFF0Fu);
   WII_CHECK_U32(fixture.cpu.gpr[8], 0xFFFFFFFFu);
   WII_CHECK_U32(fixture.cpu.gpr[11] >> 28, 0x8u);

   fixture_free(&fixture);
}

WII_TEST(cpu_fp_load_store_update_and_indexed_forms)
{
   /* D-form (op << 26 | frS << 21 | rA << 16 | d): lfsu 49, lfdu 51, stfsu 53,
    * stfdu 55. X-form under opcode 31 (frS << 21 | rA << 16 | rB << 11 |
    * XO << 1): lfsx 535, lfsux 567, lfdx 599, lfdux 631, stfsx 663,
    * stfsux 695, stfdx 727, stfdux 759. Update forms write the address back
    * to rA. */
   const uint32_t code[] = {
      0x3CA08000u, /* lis r5, 0x8000 */
      0x38A50200u, /* addi r5, r5, 0x200 */
      0x38C00008u, /* li r6, 8 */
      0xC4250000u, /* lfsu f1, 0(r5): r5 stays 0x80000200 */
      0xCC450008u, /* lfdu f2, 8(r5): r5 = 0x80000208 */
      0x7C65342Eu, /* lfsx f3, r5, r6 (0x80000210) */
      0x7C8534AEu, /* lfdx f4, r5, r6 (0x80000210 as double) */
      0x38E00020u, /* li r7, 32 */
      0x7CA53C6Eu, /* lfsux f5, r5, r7: r5 = 0x80000208 + 32 */
      0x3D008000u, /* lis r8, 0x8000 */
      0x61080300u, /* ori r8, r8, 0x300 */
      0xD4280004u, /* stfsu f1, 4(r8): r8 = 0x80000304 */
      0xDC480004u, /* stfdu f2, 4(r8): r8 = 0x80000308 */
      0x39200010u, /* li r9, 16 */
      0x7C684D2Eu, /* stfsx f3, r8, r9 (0x80000318) */
      0x7C884DAEu, /* stfdx f4, r8, r9 (0x80000318) overwrites */
      0x7C284D6Eu, /* stfsux f1, r8, r9: r8 = 0x80000318 */
      0x7C484DEEu, /* stfdux f2, r8, r9: r8 = 0x80000328 */
      0x3D408000u, /* lis r10, 0x8000 */
      0x614A0200u, /* ori r10, r10, 0x200 */
      0x39600008u, /* li r11, 8 */
      0x7CCA5CEEu, /* lfdux f6, r10, r11: r10 = 0x80000208 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   uint32_t word = 0;

   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80000200u, 4, 0x3FC00000u)); /* 1.5f */
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80000208u, 4, 0x40091EB8u)); /* 3.14 hi */
   WII_CHECK(wii_mem_write(&fixture.memory, 0x8000020Cu, 4, 0x51EB851Fu)); /* 3.14 lo */
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80000210u, 4, 0xC0000000u)); /* -2.0f */
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80000214u, 4, 0x00000000u));
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80000228u, 4, 0x41200000u)); /* 10.0f */
   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.unsupported_count, 0u);

   WII_CHECK(fixture.cpu.fpr[1] == 1.5);
   WII_CHECK(fixture.cpu.ps1[1] == 1.5); /* a single fills both slots */
   WII_CHECK(fixture.cpu.fpr[2] == 3.14);
   WII_CHECK(fixture.cpu.fpr[3] == -2.0);
   WII_CHECK(fixture.cpu.fpr[4] == -2.0); /* 0xC0000000_00000000 */
   WII_CHECK(fixture.cpu.fpr[5] == 10.0);
   WII_CHECK(fixture.cpu.fpr[6] == 3.14);
   WII_CHECK_U32(fixture.cpu.gpr[5], 0x80000228u);
   WII_CHECK_U32(fixture.cpu.gpr[6], 8u);
   WII_CHECK_U32(fixture.cpu.gpr[8], 0x80000328u);
   WII_CHECK_U32(fixture.cpu.gpr[10], 0x80000208u);

   WII_CHECK(wii_mem_read(&fixture.memory, 0x80000304u, 4, &word));
   WII_CHECK_U32(word, 0x3FC00000u);          /* stfsu f1 */
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80000308u, 4, &word));
   WII_CHECK_U32(word, 0x40091EB8u);          /* stfdu f2, high word */
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80000318u, 4, &word));
   WII_CHECK_U32(word, 0x3FC00000u);          /* stfsux f1 replaced stfdx */
   WII_CHECK(wii_mem_read(&fixture.memory, 0x8000031Cu, 4, &word));
   WII_CHECK_U32(word, 0x00000000u);          /* stfdx f4, low word */
   WII_CHECK(wii_mem_read(&fixture.memory, 0x80000328u, 4, &word));
   WII_CHECK_U32(word, 0x40091EB8u);          /* stfdux f2 */
   WII_CHECK(wii_mem_read(&fixture.memory, 0x8000032Cu, 4, &word));
   WII_CHECK_U32(word, 0x51EB851Fu);
   fixture_free(&fixture);
}

/* Regression: dcbst was missing, so libogc's DCStoreRange (and with it
 * VIDEO_Init and every console program) raised a program exception. The
 * cache operations have no architectural effect on registers or memory. */
WII_TEST(cpu_cache_operations_are_no_ops)
{
   const uint32_t code[] = {
      0x3C608000u, /* lis r3, 0x8000 */
      0x7C00186Cu, /* dcbst 0, r3 */
      0x7C0018ACu, /* dcbf 0, r3 */
      0x7C001BACu, /* dcbi 0, r3 */
      0x7C001FACu, /* icbi 0, r3 */
      0x7C001A2Cu, /* dcbt 0, r3 */
      0x7C0019ECu, /* dcbtst 0, r3 */
      0x38800001u, /* li r4, 1 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   wii_cpu_set_guest_mode(&fixture.cpu, true);
   wii_cpu_set_sc_halt(&fixture.cpu, true);

   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[4], 1u);
   WII_CHECK_U32(fixture.cpu.unsupported_count, 0u);
   WII_CHECK_U32(fixture.cpu.exception_count, 0u);

   fixture_free(&fixture);
}

/* Regression: mcrf was missing; newlib's vfprintf uses it, so some printf
 * formats in libogc programs raised a program exception. */
WII_TEST(cpu_mcrf_copies_a_condition_field)
{
   const uint32_t code[] = {
      0x3C601234u, /* lis r3, 0x1234 */
      0x60635678u, /* ori r3, r3, 0x5678 */
      0x7C6FF120u, /* mtcrf 0xFF, r3 */
      0x4E000000u, /* mcrf cr4, cr0 */
      0x4C1C0000u, /* mcrf cr0, cr7 */
      0x7C800026u, /* mfcr r4 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   wii_cpu_set_guest_mode(&fixture.cpu, true);
   wii_cpu_set_sc_halt(&fixture.cpu, true);

   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[4], 0x82341678u);
   WII_CHECK_U32(fixture.cpu.unsupported_count, 0u);

   fixture_free(&fixture);
}

/* Exit mode delivers libogc's hardware-sync sc to the guest's handler and
 * halts only at the test programs' exit sc, marked by r0. */
WII_TEST(cpu_sc_exit_mode_delivers_sc_and_halts_at_the_marker)
{
   const uint32_t code[] = {
      0x38800001u, /* li r4, 1 */
      0x38000000u, /* li r0, 0 */
      0x44000002u, /* sc: to the handler */
      0x38840001u, /* addi r4, r4, 1 */
      0x3C005455u, /* lis r0, 0x5455 */
      0x60004358u, /* ori r0, r0, 0x4358: WII_SC_EXIT_MARKER */
      0x44000002u, /* sc: exit */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80000C00u, 4, 0x38A00007u)); /* li r5, 7 */
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80000C04u, 4, 0x4C000064u)); /* rfi */
   wii_cpu_set_guest_mode(&fixture.cpu, true);
   wii_cpu_set_sc_exit(&fixture.cpu);

   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[4], 2u);
   WII_CHECK_U32(fixture.cpu.gpr[5], 7u);
   WII_CHECK_U32(fixture.cpu.exception_count, 1u);
   WII_CHECK_U32(fixture.cpu.pc, 0x80003100u + 7u * 4u);

   fixture_free(&fixture);
}

/* Exit mode still halts at a bare sc when the guest installed no handler:
 * the assembly test programs end that way and report through r3. */
WII_TEST(cpu_sc_exit_mode_halts_without_a_handler)
{
   const uint32_t code[] = {
      0x3860002Au, /* li r3, 42 */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   wii_cpu_set_guest_mode(&fixture.cpu, true);
   wii_cpu_set_sc_exit(&fixture.cpu);

   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[3], 42u);
   WII_CHECK_U32(fixture.cpu.exception_count, 0u);

   fixture_free(&fixture);
}

/* Idle skipping (wii_cpu_set_idle). The hook reports the next device event
 * as an absolute timebase. */
static uint64_t s_idle_event;
static unsigned s_idle_calls;

static uint64_t
idle_event(void *ctx)
{
   (void) ctx;
   s_idle_calls++;
   return s_idle_event;
}

static void
idle_fixture(cpu_fixture *fixture, uint32_t branch, bool hook)
{
   const uint32_t code[] = { branch };
   fixture_init(fixture, code, WII_ARRAY_SIZE(code));
   wii_cpu_set_guest_mode(&fixture->cpu, true);
   fixture->cpu.msr |= WII_MSR_EE;
   s_idle_calls = 0;
   if (hook) {
      wii_cpu_set_idle(&fixture->cpu, idle_event, NULL);
   }
}

WII_TEST(cpu_idle_branch_skips_to_the_next_event)
{
   cpu_fixture fixture;
   idle_fixture(&fixture, 0x48000000u /* b . */, true);
   s_idle_event = 5000u;

   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   WII_CHECK_U32(fixture.cpu.pc, 0x80003100u);
   WII_CHECK_U32((uint32_t) fixture.cpu.tb, 5000u);
   WII_CHECK_U32(s_idle_calls, 1u);
   WII_CHECK_U32((uint32_t) fixture.cpu.idle_skips, 1u);
   WII_CHECK_U32((uint32_t) fixture.cpu.idle_ticks, 5000u);
   WII_CHECK_U32((uint32_t) fixture.cpu.instructions, 1u);

   /* At the event nothing is left to skip: the timebase follows the
    * instructions again, one tick per WII_CPU_INSTRUCTIONS_PER_TICK. */
   for (unsigned i = 1; i < WII_CPU_INSTRUCTIONS_PER_TICK; i++) {
      WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   }
   WII_CHECK_U32((uint32_t) fixture.cpu.tb, 5001u);
   WII_CHECK_U32((uint32_t) fixture.cpu.idle_skips, 1u);

   fixture_free(&fixture);
}

WII_TEST(cpu_idle_skip_is_capped)
{
   cpu_fixture fixture;
   idle_fixture(&fixture, 0x48000000u, true);
   s_idle_event = UINT64_MAX;

   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   WII_CHECK(fixture.cpu.tb == WII_CPU_IDLE_MAX_SKIP);

   fixture_free(&fixture);
}

WII_TEST(cpu_idle_skip_needs_ee_an_unlinked_self_branch_and_a_hook)
{
   cpu_fixture fixture;
   s_idle_event = 5000u;

   idle_fixture(&fixture, 0x48000000u, true);
   fixture.cpu.msr &= ~WII_MSR_EE;
   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   WII_CHECK_U32((uint32_t) fixture.cpu.idle_skips, 0u);
   WII_CHECK_U32(s_idle_calls, 0u);
   fixture_free(&fixture);

   idle_fixture(&fixture, 0x48000001u /* bl . */, true);
   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   WII_CHECK_U32((uint32_t) fixture.cpu.idle_skips, 0u);
   WII_CHECK_U32(s_idle_calls, 0u);
   fixture_free(&fixture);

   idle_fixture(&fixture, 0x48000000u, false);
   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   WII_CHECK_U32((uint32_t) fixture.cpu.idle_skips, 0u);
   fixture_free(&fixture);
}

/* Newer libogc's idle thread sets MSR[POW] in a loop, which makes the CPU nap
 * until an interrupt: sync; mtmsr r9; isync; b -12. */
WII_TEST(cpu_idle_nap_skips_to_the_next_event)
{
   cpu_fixture fixture;
   s_idle_event = 5000u;

   idle_fixture(&fixture, 0x7D200124u /* mtmsr r9 */, true);
   fixture.cpu.gpr[9] = fixture.cpu.msr | 0x00040000u;
   const uint32_t msr = fixture.cpu.msr;
   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   WII_CHECK_U32((uint32_t) fixture.cpu.tb, 5000u);
   WII_CHECK_U32((uint32_t) fixture.cpu.idle_skips, 1u);
   WII_CHECK_U32(fixture.cpu.msr, msr); /* waking clears POW */
   fixture_free(&fixture);

   /* No nap without POW, and none that an interrupt could not end. */
   idle_fixture(&fixture, 0x7D200124u, true);
   fixture.cpu.gpr[9] = fixture.cpu.msr;
   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   WII_CHECK_U32((uint32_t) fixture.cpu.idle_skips, 0u);
   fixture_free(&fixture);

   idle_fixture(&fixture, 0x7D200124u, true);
   fixture.cpu.gpr[9] = (fixture.cpu.msr & ~WII_MSR_EE) | 0x00040000u;
   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   WII_CHECK_U32((uint32_t) fixture.cpu.idle_skips, 0u);
   fixture_free(&fixture);
}

/* The SDK's idle loop polls a word an interrupt handler sets:
 *    lwz r4, 0(r5); cmpwi r4, 0; beq -8
 * With external interrupts on and the word in RAM, nothing but an
 * interrupt can end it, so its branch skips like `b .`. */
static void
poll_fixture(cpu_fixture *fixture, const uint32_t loop[3], uint32_t address, uint32_t value)
{
   fixture_init(fixture, loop, 3);
   wii_cpu_set_guest_mode(&fixture->cpu, true);
   fixture->cpu.msr |= WII_MSR_EE;
   fixture->cpu.gpr[5] = address;
   WII_CHECK(wii_mem_write(&fixture->memory, address, 4, value));
   s_idle_calls = 0;
   wii_cpu_set_idle(&fixture->cpu, idle_event, NULL);
}

static const uint32_t s_poll_beq[3] = {
   0x80850000u, /* lwz r4, 0(r5) */
   0x2C040000u, /* cmpwi r4, 0 */
   0x4182FFF8u, /* beq -8 */
};

WII_TEST(cpu_idle_poll_loop_skips_to_the_next_event)
{
   cpu_fixture fixture;
   s_idle_event = 5000u;

   poll_fixture(&fixture, s_poll_beq, 0x80004000u, 0);
   for (unsigned i = 0; i < 3; i++) {
      WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   }
   WII_CHECK_U32(fixture.cpu.pc, 0x80003100u);
   WII_CHECK_U32((uint32_t) fixture.cpu.tb, 5000u);
   WII_CHECK_U32((uint32_t) fixture.cpu.idle_skips, 1u);
   WII_CHECK_U32(s_idle_calls, 1u);
   fixture_free(&fixture);

   /* Waiting for a word to clear, through MEM1's uncached mirror. */
   const uint32_t poll_bne[3] = {0x80850000u, 0x2C040000u, 0x4082FFF8u /* bne -8 */};
   poll_fixture(&fixture, poll_bne, 0xC0004000u, 1u);
   for (unsigned i = 0; i < 3; i++) {
      WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   }
   WII_CHECK_U32(fixture.cpu.pc, 0x80003100u);
   WII_CHECK_U32((uint32_t) fixture.cpu.idle_skips, 1u);
   fixture_free(&fixture);
}

/* The recompiler has no block for the loop, but may have one for its second
 * instruction, which would run the branch natively and never skip. */
WII_TEST(cpu_step_unblocked_runs_a_whole_poll_loop)
{
   cpu_fixture fixture;
   s_idle_event = 5000u;

   poll_fixture(&fixture, s_poll_beq, 0x80004000u, 0);
   WII_CHECK_U32(wii_cpu_step_unblocked(&fixture.cpu), 3u);
   WII_CHECK_U32(fixture.cpu.pc, 0x80003100u);
   WII_CHECK_U32((uint32_t) fixture.cpu.idle_skips, 1u);
   /* The word is set: the loop ends, without a skip. */
   WII_CHECK(wii_mem_write(&fixture.memory, 0x80004000u, 4, 1u));
   WII_CHECK_U32(wii_cpu_step_unblocked(&fixture.cpu), 3u);
   WII_CHECK_U32(fixture.cpu.pc, 0x8000310Cu);
   WII_CHECK_U32((uint32_t) fixture.cpu.idle_skips, 1u);
   fixture_free(&fixture);

   /* Anything else is one step, and so is a fault in the loop. */
   const uint32_t other[3] = {0x80850000u, 0x2C040001u /* cmpwi r4, 1 */, 0x4182FFF8u};
   poll_fixture(&fixture, other, 0x80004000u, 0);
   WII_CHECK_U32(wii_cpu_step_unblocked(&fixture.cpu), 1u);
   WII_CHECK_U32(fixture.cpu.pc, 0x80003104u);
   fixture_free(&fixture);
   poll_fixture(&fixture, s_poll_beq, 0x80004000u, 0);
   fixture.cpu.gpr[5] = 0x70000000u;
   WII_CHECK_U32(wii_cpu_step_unblocked(&fixture.cpu), 1u);
   fixture_free(&fixture);
}

/* Only the loop that will go round again, unchanged, is idle. */
WII_TEST(cpu_idle_poll_loop_needs_the_exact_loop)
{
   cpu_fixture fixture;
   s_idle_event = 5000u;

   /* The word is already set: the branch falls through. */
   poll_fixture(&fixture, s_poll_beq, 0x80004000u, 1u);
   for (unsigned i = 0; i < 3; i++) {
      WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   }
   WII_CHECK_U32(fixture.cpu.pc, 0x8000310Cu);
   WII_CHECK_U32(s_idle_calls, 0u);
   fixture_free(&fixture);

   /* External interrupts off: nothing will set the word. */
   poll_fixture(&fixture, s_poll_beq, 0x80004000u, 0);
   fixture.cpu.msr &= ~WII_MSR_EE;
   for (unsigned i = 0; i < 3; i++) {
      WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   }
   WII_CHECK_U32(s_idle_calls, 0u);
   fixture_free(&fixture);

   static const uint32_t not_idle[][3] = {
      {0x80A50000u, 0x2C050000u, 0x4182FFF8u}, /* lwz r5, 0(r5): the address moves */
      {0x80850000u, 0x2C040001u, 0x4182FFF8u}, /* cmpwi r4, 1 */
      {0x80850000u, 0x2C030000u, 0x4182FFF8u}, /* cmpwi r3, 0: not the loaded register */
      {0x80850000u, 0x2C040000u, 0x4180FFF8u}, /* blt -8: not the EQ bit */
      {0x80850000u, 0x2C040000u, 0x4182FFF9u}, /* beql -8: a call */
   };
   for (size_t i = 0; i < WII_ARRAY_SIZE(not_idle); i++) {
      poll_fixture(&fixture, not_idle[i], 0x80004000u, 0);
      for (unsigned step = 0; step < 3; step++) {
         WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
      }
      WII_CHECK_U32(s_idle_calls, 0u);
      WII_CHECK(!wii_cpu_idle_poll_loop(not_idle[i]));
      fixture_free(&fixture);
   }
   WII_CHECK(wii_cpu_idle_poll_loop(s_poll_beq));
}

/* Run `b .` until the decrementer exception leaves the loop; report the
 * timebase and SRR0 at that point. */
static void
run_to_decrementer(bool hook, uint64_t *tb, uint32_t *srr0, uint32_t *steps)
{
   cpu_fixture fixture;
   idle_fixture(&fixture, 0x48000000u, hook);
   s_idle_event = UINT64_MAX;
   fixture.cpu.dec = 3000u;
   *steps = 0;
   while (fixture.cpu.pc == 0x80003100u && *steps < 30000u) {
      WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
      (*steps)++;
   }
   WII_CHECK_U32(fixture.cpu.pc & 0xFFFFu, 0x0900u);
   *tb = fixture.cpu.tb;
   *srr0 = fixture.cpu.srr0;
   fixture_free(&fixture);
}

WII_TEST(cpu_idle_skip_delivers_the_decrementer_on_time)
{
   uint64_t tb_plain = 0;
   uint64_t tb_skip = 0;
   uint32_t srr0_plain = 0;
   uint32_t srr0_skip = 0;
   uint32_t steps_plain = 0;
   uint32_t steps_skip = 0;

   run_to_decrementer(false, &tb_plain, &srr0_plain, &steps_plain);
   run_to_decrementer(true, &tb_skip, &srr0_skip, &steps_skip);
   WII_CHECK(tb_skip == tb_plain);
   WII_CHECK(tb_plain == 3000u);
   WII_CHECK_U32(srr0_skip, srr0_plain);
   WII_CHECK_U32(steps_plain, 3000u * WII_CPU_INSTRUCTIONS_PER_TICK);
   WII_CHECK(steps_skip <= WII_CPU_INSTRUCTIONS_PER_TICK + 1u);
}

/* The timebase and decrementer count at a quarter of the bus clock, once per
 * 12 core cycles; the model takes WII_CPU_INSTRUCTIONS_PER_TICK (8)
 * instructions per tick. */
WII_TEST(cpu_timebase_ticks_once_per_eight_instructions)
{
   const uint32_t code[] = { 0x60000000u, 0x4BFFFFFCu }; /* nop; b -4 */
   cpu_fixture fixture;

   WII_CHECK_U32(WII_CPU_INSTRUCTIONS_PER_TICK, 8u);
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));
   wii_cpu_set_guest_mode(&fixture.cpu, true);
   fixture.cpu.dec = 3u;
   for (unsigned i = 0; i < 7u; i++) {
      WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   }
   WII_CHECK(fixture.cpu.tb == 0u);
   WII_CHECK_U32(fixture.cpu.dec, 3u);
   WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   WII_CHECK(fixture.cpu.tb == 1u);
   WII_CHECK_U32(fixture.cpu.dec, 2u);
   for (unsigned i = 0; i < 16u; i++) {
      WII_CHECK(wii_cpu_step(&fixture.cpu) == WII_HALT_NONE);
   }
   WII_CHECK(fixture.cpu.tb == 3u);
   WII_CHECK_U32(fixture.cpu.dec, 0u);
   WII_CHECK(fixture.cpu.dec_pending); /* MSR[EE] is off */
   fixture_free(&fixture);
}

/* The recompiler accounts for a run of blocks at once, and limits the run
 * to the instructions left before the decrementer reaches 0. */
WII_TEST(cpu_advance_matches_single_steps)
{
   wii_cpu cpu;
   wii_cpu_init(&cpu, NULL, 0u);
   wii_cpu_set_guest_mode(&cpu, true);
   cpu.dec = 10u;

   WII_CHECK_U32(wii_cpu_instructions_to_decrementer(&cpu), 80u);
   wii_cpu_advance(&cpu, 21u);
   WII_CHECK(cpu.tb == 2u);
   WII_CHECK_U32(cpu.tb_phase, 5u);
   WII_CHECK_U32(cpu.dec, 8u);
   WII_CHECK_U32(wii_cpu_instructions_to_decrementer(&cpu), 59u);
   wii_cpu_advance(&cpu, 59u);
   WII_CHECK_U32(cpu.dec, 0u);
   WII_CHECK(cpu.dec_pending);
   WII_CHECK(cpu.tb == 10u);
   WII_CHECK_U32(wii_cpu_instructions_to_decrementer(&cpu), UINT32_MAX);

   /* Outside guest mode the decrementer does not count. */
   wii_cpu_set_guest_mode(&cpu, false);
   cpu.dec = 5u;
   wii_cpu_advance(&cpu, 80u);
   WII_CHECK_U32(cpu.dec, 5u);
   WII_CHECK(cpu.tb == 20u);
   WII_CHECK_U32(wii_cpu_instructions_to_decrementer(&cpu), UINT32_MAX);
}

/* The architecture lists no FPSCR change for the register moves and fsel. */
WII_TEST(cpu_fp_moves_leave_the_fpscr_alone)
{
   const uint32_t program[] = {
      0xFC600890u, /* fmr f3, f1 */
      0xFC800850u, /* fneg f4, f1 */
      0xFCA00A10u, /* fabs f5, f1 */
      0xFCC00910u, /* fnabs f6, f1 */
      0xFCE110AEu, /* fsel f7, f1, f2, f2 */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, program, WII_ARRAY_SIZE(program));
   fixture.cpu.fpr[1] = -1.5;
   fixture.cpu.fpr[2] = 2.5;
   fixture.cpu.fpscr = 0x00011004u;
   for (unsigned i = 0; i < WII_ARRAY_SIZE(program); i++) {
      wii_cpu_step(&fixture.cpu);
      WII_CHECK_U32(fixture.cpu.fpscr, 0x00011004u);
   }
   WII_CHECK(fixture.cpu.fpr[3] == -1.5 && fixture.cpu.fpr[4] == 1.5);
   WII_CHECK(fixture.cpu.fpr[5] == 1.5 && fixture.cpu.fpr[6] == -1.5);
   WII_CHECK(fixture.cpu.fpr[7] == 2.5);
   fixture_free(&fixture);
}

/* A compare writes FL, FG, FE, FU to the CR field and to FPSCR[FPCC]; the
 * integer compares' summary overflow has no part in it. */
WII_TEST(cpu_fp_compare_sets_fpcc_and_ignores_so)
{
   const uint32_t program[] = {
      0xFC811000u, /* fcmpu cr1, f1, f2 */
      0xFD020840u, /* fcmpo cr2, f2, f1 */
      0xFC011800u, /* fcmpu cr0, f1, f3 (QNaN) */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, program, WII_ARRAY_SIZE(program));
   fixture.cpu.fpr[1] = -1.5;
   fixture.cpu.fpr[2] = 2.5;
   fixture.cpu.fpr[3] = NAN;
   fixture.cpu.xer = 0x80000000u;
   fixture.cpu.fpscr = 0x00010000u; /* C must survive */
   wii_cpu_step(&fixture.cpu);
   WII_CHECK_U32(fixture.cpu.cr, 0x08000000u);
   WII_CHECK_U32(fixture.cpu.fpscr, 0x00018000u);
   wii_cpu_step(&fixture.cpu);
   WII_CHECK_U32(fixture.cpu.cr, 0x08400000u);
   WII_CHECK_U32(fixture.cpu.fpscr, 0x00014000u);
   wii_cpu_step(&fixture.cpu);
   WII_CHECK_U32(fixture.cpu.cr, 0x18400000u);
   WII_CHECK_U32(fixture.cpu.fpscr, 0x00011000u);
   fixture_free(&fixture);
}

WII_TEST(cpu_mtfsfi_writes_one_field)
{
   const uint32_t program[] = {
      0xFF80510Cu, /* mtfsfi 7, 5 */
      0xFC00010Cu, /* mtfsfi 0, 0 */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, program, WII_ARRAY_SIZE(program));
   fixture.cpu.fpscr = 0x9000A003u;
   wii_cpu_step(&fixture.cpu);
   WII_CHECK_U32(fixture.cpu.fpscr, 0x9000A005u);
   wii_cpu_step(&fixture.cpu);
   WII_CHECK_U32(fixture.cpu.fpscr, 0x0000A005u);
   WII_CHECK_U32((uint32_t) fixture.cpu.halt, (uint32_t) WII_HALT_NONE);
   fixture_free(&fixture);
}

/* rlwimi. records CR0 from the merged result, like rlwinm. does. */
WII_TEST(cpu_rlwimi_record_sets_cr0)
{
   const uint32_t code[] = {
      0x3860FFFFu, /* li r3, -1 */
      0x38800000u, /* li r4, 0 */
      0x50640001u, /* rlwimi. r4, r3, 0, 0, 0 (r4 = 0x80000000) */
      0x44000002u, /* sc */
   };
   cpu_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[4], 0x80000000u);
   WII_CHECK_U32(fixture.cpu.cr >> 28, 0x8u); /* LT */

   fixture_free(&fixture);
}
