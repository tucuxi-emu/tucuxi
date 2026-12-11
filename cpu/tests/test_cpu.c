#include "test.h"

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
   WII_CHECK_U32(fixture.cpu.fpscr, 0xDEADBEEFu);

   uint64_t high_only = 0;
   uint64_t both_halves = 0;
   memcpy(&high_only, &fixture.cpu.fpr[3], sizeof(high_only));
   memcpy(&both_halves, &fixture.cpu.fpr[4], sizeof(both_halves));
   WII_CHECK(high_only == 0x00000000DEAD5678ULL);
   WII_CHECK(both_halves == 0x00000000DEADBEEFULL);

   fixture_free(&fixture);
}
