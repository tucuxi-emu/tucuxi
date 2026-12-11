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
