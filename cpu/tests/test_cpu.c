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
   WII_CHECK(fabs(fixture.cpu.fpr[11] - 0.25) < 1e-9);
   WII_CHECK(fabs(fixture.cpu.fpr[12] - 0.5) < 1e-9);

   fixture_free(&fixture);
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
      0xE065000Cu, /* lswi r3, r5, 12 */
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
      0xE8653800u, /* lswx r3, r5, r7 */
      0x44000002u,
   };
   fixture_init(&fixture, partial, WII_ARRAY_SIZE(partial));
   for (unsigned i = 0; i < 3; i++) {
      WII_CHECK(wii_mem_write(&fixture.memory, 0x80000200u + i * 4, 4, source[i]));
   }
   WII_CHECK(wii_cpu_run(&fixture.cpu, 100) == WII_HALT_SC);
   WII_CHECK_U32(fixture.cpu.gpr[4], 0x55667788u);
   WII_CHECK_U32(fixture.cpu.gpr[5], 0x99000000u);

   /* stswi r3, r6, 6 writes the top six bytes of r3 and r4. */
   const uint32_t store[] = {
      0x3C63AABBu, 0x6063CCDDu, /* r3 = 0xAABBCCDD */
      0x3C84EEFFu, 0x60840011u, /* r4 = 0xEEFF0011 */
      0x3CC08000u, 0x38C60200u, /* r6 = 0x80000200 */
      0xE4660006u,              /* stswi r3, r6, 6 */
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
