/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "wii/cpu.h"
#include "wii/recomp.h"
#include "wii/recomp_emit.h"

/*
 * The emitted function is PowerPC, so the host cannot call it directly. These
 * tests load it into guest memory and execute it with the interpreter acting
 * as the host CPU: r3 points at a mirror of wii_cpu in guest memory, r1 is a
 * guest stack, and the return address is an `sc` that halts the run. The
 * mirror's GPRs and PC are then compared with the guest semantics.
 */

#define GUEST_ADDR 0x80003100u
#define CODE_ADDR  0x80005000u
#define EXIT_ADDR  0x80006000u
#define MIRROR_ADDR 0x80020000u
#define STACK_ADDR 0x80030000u

typedef struct emit_fixture
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_cpu host;
} emit_fixture;

static void
fixture_init(emit_fixture *fixture)
{
   fixture->mem1 = calloc(1, 0x100000);
   fixture->mem2 = calloc(1, 0x100000);
   WII_CHECK(fixture->mem1 != NULL);
   WII_CHECK(fixture->mem2 != NULL);
   WII_CHECK(wii_memory_init(&fixture->memory, fixture->mem1, 0x100000,
                             fixture->mem2, 0x100000));
}

static void
fixture_free(emit_fixture *fixture)
{
   free(fixture->mem1);
   free(fixture->mem2);
}

static void
load_guest(emit_fixture *fixture, const uint32_t *words, size_t count)
{
   for (size_t i = 0; i < count; i++) {
      WII_CHECK(wii_mem_write(&fixture->memory, GUEST_ADDR + (uint32_t) i * 4,
                              4, words[i]));
   }
}

static void
mirror_write32(emit_fixture *fixture, uint32_t offset, uint32_t value)
{
   WII_CHECK(wii_mem_write(&fixture->memory, MIRROR_ADDR + offset, 4, value));
}

static uint32_t
mirror_read32(emit_fixture *fixture, uint32_t offset)
{
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&fixture->memory, MIRROR_ADDR + offset, 4, &value));
   return value;
}

static void
mirror_set_gpr(emit_fixture *fixture, unsigned reg, uint32_t value)
{
   mirror_write32(fixture,
                  (uint32_t) offsetof(wii_cpu, gpr) + reg * 4u,
                  value);
}

static uint32_t
mirror_get_gpr(emit_fixture *fixture, unsigned reg)
{
   return mirror_read32(fixture,
                        (uint32_t) offsetof(wii_cpu, gpr) + reg * 4u);
}

static void
mirror_reset(emit_fixture *fixture)
{
   WII_CHECK(wii_mem_zero(&fixture->memory, MIRROR_ADDR, sizeof(wii_cpu)));
   mirror_write32(fixture, (uint32_t) offsetof(wii_cpu, pc), GUEST_ADDR);
   mirror_write32(fixture, (uint32_t) offsetof(wii_cpu, lr), EXIT_ADDR);
   mirror_set_gpr(fixture, 1, STACK_ADDR);
}

static wii_recomp_block
discover_guest(emit_fixture *fixture)
{
   wii_recomp_block block;
   WII_CHECK(wii_recomp_discover(&fixture->memory, GUEST_ADDR, &block));
   return block;
}

/** Emit the block, run it as guest code, and return the word count. */
static size_t
emit_and_run(emit_fixture *fixture, const wii_recomp_block *block)
{
   uint32_t code[WII_RECOMP_MAX_CODE_WORDS];
   wii_recomp_emitter emitter;

   wii_recomp_emitter_init(&emitter, code, WII_ARRAY_SIZE(code));
   WII_CHECK(wii_recomp_emit_block(&emitter, block, NULL));
   WII_CHECK(emitter.count > 0);
   WII_CHECK(!emitter.overflow);
   for (size_t i = 0; i < emitter.count; i++) {
      WII_CHECK(wii_mem_write(&fixture->memory, CODE_ADDR + (uint32_t) i * 4,
                              4, code[i]));
   }
   WII_CHECK(wii_mem_write(&fixture->memory, EXIT_ADDR, 4, 0x44000002u));

   wii_cpu_init(&fixture->host, &fixture->memory, CODE_ADDR);
   fixture->host.gpr[3] = MIRROR_ADDR;
   fixture->host.gpr[1] = STACK_ADDR;
   fixture->host.lr = EXIT_ADDR;
   WII_CHECK(wii_cpu_run(&fixture->host, 100000) == WII_HALT_SC);
   return emitter.count;
}

WII_TEST(recomp_emit_addi_block)
{
   const uint32_t program[] = {
      0x38600029u, /* addi r3, r0, 41 */
      0x38630001u, /* addi r3, r3, 1 */
      0x4E800020u, /* blr */
   };
   emit_fixture fixture;
   fixture_init(&fixture);
   load_guest(&fixture, program, WII_ARRAY_SIZE(program));
   mirror_reset(&fixture);

   wii_recomp_block block = discover_guest(&fixture);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_RETURN);

   const size_t words = emit_and_run(&fixture, &block);
   WII_CHECK(words > 10);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 3), 42u);
   WII_CHECK_U32(mirror_read32(&fixture, (uint32_t) offsetof(wii_cpu, pc)),
                 EXIT_ADDR);

   fixture_free(&fixture);
}

/* The idle branch is left to the interpreter, which can skip the wait: the
 * block stops before it and exits to its address. */
WII_TEST(recomp_block_stops_before_the_idle_branch)
{
   const uint32_t program[] = {
      0x38600029u, /* addi r3, r0, 41 */
      0x38630001u, /* addi r3, r3, 1 */
      0x48000000u, /* b . */
   };
   emit_fixture fixture;
   fixture_init(&fixture);
   load_guest(&fixture, program, WII_ARRAY_SIZE(program));
   mirror_reset(&fixture);

   wii_recomp_block block = discover_guest(&fixture);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_IDLE);
   WII_CHECK_U32(block.count, 2u);
   WII_CHECK_U32(block.next_pc, GUEST_ADDR + 8u);

   (void) emit_and_run(&fixture, &block);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 3), 42u);
   WII_CHECK_U32(mirror_read32(&fixture, (uint32_t) offsetof(wii_cpu, pc)),
                 GUEST_ADDR + 8u);

   /* A block starting at the branch is empty: nothing to compile. */
   wii_recomp_block idle;
   WII_CHECK(!wii_recomp_discover(&fixture.memory, GUEST_ADDR + 8u, &idle));
   WII_CHECK_U32((uint32_t) idle.end, (uint32_t) WII_RECOMP_END_IDLE);
   WII_CHECK_U32(idle.count, 0u);

   /* bl . is a call, not an idle loop. */
   WII_CHECK(wii_mem_write(&fixture.memory, GUEST_ADDR + 8u, 4, 0x48000001u));
   WII_CHECK(wii_recomp_discover(&fixture.memory, GUEST_ADDR + 8u, &idle));
   WII_CHECK_U32((uint32_t) idle.end, (uint32_t) WII_RECOMP_END_BRANCH);

   fixture_free(&fixture);
}

/* So is newer libogc's nap, but no other mtmsr. */
WII_TEST(recomp_block_stops_before_the_idle_nap)
{
   const uint32_t program[] = {
      0x7C0004ACu, /* sync */
      0x7D200124u, /* mtmsr r9 */
      0x4C00012Cu, /* isync */
      0x4BFFFFF4u, /* b -12 */
   };
   emit_fixture fixture;
   fixture_init(&fixture);
   load_guest(&fixture, program, WII_ARRAY_SIZE(program));

   wii_recomp_block block = discover_guest(&fixture);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_IDLE);
   WII_CHECK_U32(block.count, 1u);

   WII_CHECK(wii_mem_write(&fixture.memory, GUEST_ADDR + 12u, 4, 0x4E800020u /* blr */));
   WII_CHECK(wii_recomp_discover(&fixture.memory, GUEST_ADDR, &block));
   WII_CHECK(block.end != WII_RECOMP_END_IDLE);
   WII_CHECK(block.count >= 2u);

   fixture_free(&fixture);
}

/* The SDK's polling idle loop is left to the interpreter too. */
WII_TEST(recomp_block_stops_before_the_idle_poll_loop)
{
   const uint32_t program[] = {
      0x38600029u, /* addi r3, r0, 41 */
      0x38630001u, /* addi r3, r3, 1 */
      0x80850000u, /* lwz r4, 0(r5) */
      0x2C040000u, /* cmpwi r4, 0 */
      0x4182FFF8u, /* beq -8 */
   };
   emit_fixture fixture;
   fixture_init(&fixture);
   load_guest(&fixture, program, WII_ARRAY_SIZE(program));

   wii_recomp_block block = discover_guest(&fixture);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_IDLE);
   WII_CHECK_U32(block.count, 2u);
   WII_CHECK_U32(block.next_pc, GUEST_ADDR + 8u);

   wii_recomp_block idle;
   WII_CHECK(!wii_recomp_discover(&fixture.memory, GUEST_ADDR + 8u, &idle));
   WII_CHECK_U32((uint32_t) idle.end, (uint32_t) WII_RECOMP_END_IDLE);
   WII_CHECK_U32(idle.count, 0u);

   /* With a different compare it is an ordinary loop. */
   WII_CHECK(wii_mem_write(&fixture.memory, GUEST_ADDR + 12u, 4, 0x2C040001u));
   WII_CHECK(wii_recomp_discover(&fixture.memory, GUEST_ADDR + 8u, &idle));
   WII_CHECK_U32((uint32_t) idle.end, (uint32_t) WII_RECOMP_END_CONDITIONAL);

   fixture_free(&fixture);
}

WII_TEST(recomp_emit_logical_and_rotate)
{
   const uint32_t program[] = {
      0x3C801234u, /* lis r4, 0x1234 */
      0x60845678u, /* ori r4, r4, 0x5678 */
      0x5485463Eu, /* rlwinm r5, r4, 8, 24, 31 */
      0x68A6FFFFu, /* xori r6, r5, 0xffff */
      0x4E800020u, /* blr */
   };
   emit_fixture fixture;
   fixture_init(&fixture);
   load_guest(&fixture, program, WII_ARRAY_SIZE(program));
   mirror_reset(&fixture);

   wii_recomp_block block = discover_guest(&fixture);
   emit_and_run(&fixture, &block);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 4), 0x12345678u);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 5), 0x00000012u);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 6), 0x0000FFEDu);

   fixture_free(&fixture);
}

WII_TEST(recomp_emit_arithmetic)
{
   const uint32_t program[] = {
      0x3860FFFBu, /* addi r3, r0, -5 */
      0x1C830003u, /* mulli r4, r3, 3 */
      0x7CA400D0u, /* neg r5, r4 */
      0x7CC42A14u, /* add r6, r4, r5 */
      0x7CE52050u, /* subf r7, r5, r4 */
      0x7C880E70u, /* srawi r8, r4, 1 */
      0x4E800020u, /* blr */
   };
   emit_fixture fixture;
   fixture_init(&fixture);
   load_guest(&fixture, program, WII_ARRAY_SIZE(program));
   mirror_reset(&fixture);

   wii_recomp_block block = discover_guest(&fixture);
   emit_and_run(&fixture, &block);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 3), 0xFFFFFFFBu);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 4), 0xFFFFFFF1u);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 5), 15u);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 6), 0u);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 7), 0xFFFFFFE2u);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 8), 0xFFFFFFF8u);

   fixture_free(&fixture);
}

WII_TEST(recomp_emit_logical_and_shift_group)
{
   const uint32_t program[] = {
      0x7C832838u, /* and r3, r4, r5 */
      0x7C862B78u, /* or r6, r4, r5 */
      0x7C872A78u, /* xor r7, r4, r5 */
      0x7C8828F8u, /* nor r8, r4, r5 */
      0x7C895030u, /* slw r9, r4, r10 */
      0x7C8B5430u, /* srw r11, r4, r10 */
      0x7D8429D6u, /* mullw r12, r4, r5 */
      0x4E800020u, /* blr */
   };
   emit_fixture fixture;
   fixture_init(&fixture);
   load_guest(&fixture, program, WII_ARRAY_SIZE(program));
   mirror_reset(&fixture);
   mirror_set_gpr(&fixture, 4, 6);
   mirror_set_gpr(&fixture, 5, 3);
   mirror_set_gpr(&fixture, 10, 3);

   wii_recomp_block block = discover_guest(&fixture);
   emit_and_run(&fixture, &block);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 3), 2u);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 6), 7u);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 7), 5u);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 8), 0xFFFFFFF8u);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 9), 48u);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 11), 0u);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 12), 18u);

   fixture_free(&fixture);
}

WII_TEST(recomp_emit_unconditional_branch)
{
   const uint32_t program[] = {
      0x38600007u, /* addi r3, r0, 7 */
      0x48002EFCu, /* b EXIT_ADDR */
   };
   emit_fixture fixture;
   fixture_init(&fixture);
   load_guest(&fixture, program, WII_ARRAY_SIZE(program));
   mirror_reset(&fixture);

   wii_recomp_block block = discover_guest(&fixture);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_BRANCH);
   WII_CHECK_U32(block.target, EXIT_ADDR);

   emit_and_run(&fixture, &block);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 3), 7u);
   WII_CHECK_U32(mirror_read32(&fixture, (uint32_t) offsetof(wii_cpu, pc)),
                 EXIT_ADDR);

   fixture_free(&fixture);
}

WII_TEST(recomp_emit_branch_and_link_sets_lr)
{
   const uint32_t program[] = {
      0x38600007u, /* addi r3, r0, 7 */
      0x48002EFDu, /* bl EXIT_ADDR */
   };
   emit_fixture fixture;
   fixture_init(&fixture);
   load_guest(&fixture, program, WII_ARRAY_SIZE(program));
   mirror_reset(&fixture);

   wii_recomp_block block = discover_guest(&fixture);
   emit_and_run(&fixture, &block);
   WII_CHECK_U32(mirror_read32(&fixture, (uint32_t) offsetof(wii_cpu, pc)),
                 EXIT_ADDR);
   WII_CHECK_U32(mirror_read32(&fixture, (uint32_t) offsetof(wii_cpu, lr)),
                 GUEST_ADDR + 8u);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 3), 7u);
   WII_CHECK_U32(mirror_read32(&fixture, (uint32_t) offsetof(wii_cpu, lr)),
                 GUEST_ADDR + 8u);

   fixture_free(&fixture);
}

WII_TEST(recomp_emit_fallthrough_sets_next_pc)
{
   const uint32_t program[] = {
      0x38600029u, /* addi r3, r0, 41 */
      0x38630001u, /* addi r3, r3, 1 */
   };
   emit_fixture fixture;
   fixture_init(&fixture);
   load_guest(&fixture, program, WII_ARRAY_SIZE(program));
   mirror_reset(&fixture);

   wii_recomp_block block = discover_guest(&fixture);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_EXTERNAL);
   emit_and_run(&fixture, &block);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 3), 42u);
   WII_CHECK_U32(mirror_read32(&fixture, (uint32_t) offsetof(wii_cpu, pc)),
                 GUEST_ADDR + 8u);

   fixture_free(&fixture);
}

WII_TEST(recomp_emit_compare_and_conditional_paths)
{
   const uint32_t bne_program[] = {
      0x2C030005u, /* cmpwi r3, 5 */
      0x40822EFCu, /* bne EXIT_ADDR */
   };
   const uint32_t beq_program[] = {
      0x2C030005u, /* cmpwi r3, 5 */
      0x41822EFCu, /* beq EXIT_ADDR */
   };
   emit_fixture fixture;
   fixture_init(&fixture);

   load_guest(&fixture, bne_program, WII_ARRAY_SIZE(bne_program));
   wii_recomp_block block = discover_guest(&fixture);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_CONDITIONAL);
   WII_CHECK_U32(block.target, EXIT_ADDR);

   for (uint32_t value = 4; value <= 5; value++) {
      mirror_reset(&fixture);
      mirror_set_gpr(&fixture, 3, value);
      emit_and_run(&fixture, &block);
      const uint32_t expected_pc = (value == 5) ? GUEST_ADDR + 8u : EXIT_ADDR;
      const uint32_t expected_cr = (value == 5) ? 0x20000000u : 0x80000000u;
      WII_CHECK_U32(mirror_read32(&fixture,
                                  (uint32_t) offsetof(wii_cpu, pc)),
                    expected_pc);
      WII_CHECK_U32(mirror_read32(&fixture,
                                  (uint32_t) offsetof(wii_cpu, cr)),
                    expected_cr);
   }

   load_guest(&fixture, beq_program, WII_ARRAY_SIZE(beq_program));
   block = discover_guest(&fixture);
   for (uint32_t value = 4; value <= 5; value++) {
      mirror_reset(&fixture);
      mirror_set_gpr(&fixture, 3, value);
      emit_and_run(&fixture, &block);
      const uint32_t expected_pc = (value == 5) ? EXIT_ADDR : GUEST_ADDR + 8u;
      WII_CHECK_U32(mirror_read32(&fixture,
                                  (uint32_t) offsetof(wii_cpu, pc)),
                    expected_pc);
   }

   fixture_free(&fixture);
}

WII_TEST(recomp_emit_unsigned_compare)
{
   const uint32_t program[] = {
      0x28030000u, /* cmplwi r3, 0 */
      0x4E800020u, /* blr */
   };
   emit_fixture fixture;
   fixture_init(&fixture);
   load_guest(&fixture, program, WII_ARRAY_SIZE(program));
   mirror_reset(&fixture);
   mirror_set_gpr(&fixture, 3, 0xFFFFFFFFu);

   wii_recomp_block block = discover_guest(&fixture);
   emit_and_run(&fixture, &block);
   WII_CHECK_U32(mirror_read32(&fixture, (uint32_t) offsetof(wii_cpu, cr)),
                 0x40000000u);

   fixture_free(&fixture);
}

WII_TEST(recomp_emit_compare_cr_fields_and_so)
{
   const uint32_t field0_program[] = {
      0x2C030000u, /* cmpwi r3, 0 */
      0x4E800020u, /* blr */
   };
   const uint32_t field2_program[] = {
      0x2D030000u, /* cmpwi cr2, r3, 0 */
      0x4E800020u, /* blr */
   };
   emit_fixture fixture;
   fixture_init(&fixture);

   load_guest(&fixture, field0_program, WII_ARRAY_SIZE(field0_program));
   mirror_reset(&fixture);
   mirror_set_gpr(&fixture, 3, 0xFFFFFFFFu);
   mirror_write32(&fixture, (uint32_t) offsetof(wii_cpu, xer), 0x80000000u);
   mirror_write32(&fixture, (uint32_t) offsetof(wii_cpu, cr), 0x12345678u);
   wii_recomp_block block = discover_guest(&fixture);
   emit_and_run(&fixture, &block);
   WII_CHECK_U32(mirror_read32(&fixture, (uint32_t) offsetof(wii_cpu, cr)),
                 0x92345678u);

   load_guest(&fixture, field2_program, WII_ARRAY_SIZE(field2_program));
   mirror_reset(&fixture);
   mirror_set_gpr(&fixture, 3, 0xFFFFFFFFu);
   mirror_write32(&fixture, (uint32_t) offsetof(wii_cpu, xer), 0x80000000u);
   mirror_write32(&fixture, (uint32_t) offsetof(wii_cpu, cr), 0x12345678u);
   block = discover_guest(&fixture);
   emit_and_run(&fixture, &block);
   WII_CHECK_U32(mirror_read32(&fixture, (uint32_t) offsetof(wii_cpu, cr)),
                 0x12945678u);

   fixture_free(&fixture);
}

WII_TEST(recomp_emit_mfcr_and_mtcrf)
{
   const uint32_t round_trip[] = {
      0x7C600026u, /* mfcr r3 */
      0x7C6FF120u, /* mtcrf 0xff, r3 */
      0x4E800020u, /* blr */
   };
   const uint32_t partial[] = {
      0x7C680120u, /* mtcrf 0x80, r3 */
      0x4E800020u, /* blr */
   };
   emit_fixture fixture;
   fixture_init(&fixture);

   load_guest(&fixture, round_trip, WII_ARRAY_SIZE(round_trip));
   mirror_reset(&fixture);
   mirror_write32(&fixture, (uint32_t) offsetof(wii_cpu, cr), 0x89ABCDEFu);
   wii_recomp_block block = discover_guest(&fixture);
   emit_and_run(&fixture, &block);
   WII_CHECK_U32(mirror_get_gpr(&fixture, 3), 0x89ABCDEFu);
   WII_CHECK_U32(mirror_read32(&fixture, (uint32_t) offsetof(wii_cpu, cr)),
                 0x89ABCDEFu);

   load_guest(&fixture, partial, WII_ARRAY_SIZE(partial));
   mirror_reset(&fixture);
   mirror_set_gpr(&fixture, 3, 0xF0000000u);
   mirror_write32(&fixture, (uint32_t) offsetof(wii_cpu, cr), 0x12345678u);
   block = discover_guest(&fixture);
   emit_and_run(&fixture, &block);
   WII_CHECK_U32(mirror_read32(&fixture, (uint32_t) offsetof(wii_cpu, cr)),
                 0xF2345678u);

   fixture_free(&fixture);
}

WII_TEST(recomp_emit_bdnz_paths)
{
   const uint32_t program[] = {
      0x42002F00u, /* bdnz EXIT_ADDR */
   };
   emit_fixture fixture;
   fixture_init(&fixture);
   load_guest(&fixture, program, WII_ARRAY_SIZE(program));
   wii_recomp_block block = discover_guest(&fixture);

   mirror_reset(&fixture);
   mirror_write32(&fixture, (uint32_t) offsetof(wii_cpu, ctr), 2u);
   emit_and_run(&fixture, &block);
   WII_CHECK_U32(mirror_read32(&fixture, (uint32_t) offsetof(wii_cpu, ctr)),
                 1u);
   WII_CHECK_U32(mirror_read32(&fixture, (uint32_t) offsetof(wii_cpu, pc)),
                 EXIT_ADDR);

   mirror_reset(&fixture);
   mirror_write32(&fixture, (uint32_t) offsetof(wii_cpu, ctr), 1u);
   emit_and_run(&fixture, &block);
   WII_CHECK_U32(mirror_read32(&fixture, (uint32_t) offsetof(wii_cpu, ctr)),
                 0u);
   WII_CHECK_U32(mirror_read32(&fixture, (uint32_t) offsetof(wii_cpu, pc)),
                 GUEST_ADDR + 4u);

   fixture_free(&fixture);
}

WII_TEST(recomp_emit_rejects_memory_block)
{
   const uint32_t memory_program[] = {
      0x80640000u, /* lwz r3, 0(r4) */
      0x4E800020u, /* blr */
   };
   emit_fixture fixture;
   uint32_t code[WII_RECOMP_MAX_CODE_WORDS];
   wii_recomp_emitter emitter;

   fixture_init(&fixture);
   load_guest(&fixture, memory_program, WII_ARRAY_SIZE(memory_program));
   {
      wii_recomp_block block = discover_guest(&fixture);
      wii_recomp_emitter_init(&emitter, code, WII_ARRAY_SIZE(code));
      WII_CHECK(!wii_recomp_emit_block(&emitter, &block, NULL));
      WII_CHECK_U32((uint32_t) emitter.count, 0);
      WII_CHECK(!emitter.overflow);
   }

   fixture_free(&fixture);
}

/* Without the interpreter helper, an instruction with no native form is
 * rejected (CR logic has none). */
WII_TEST(recomp_emit_rejects_non_native_without_helper)
{
   const uint32_t program[] = {
      0x4CC63182u, /* crxor 6, 6, 6 */
      0x4E800020u, /* blr */
   };
   emit_fixture fixture;
   uint32_t code[WII_RECOMP_MAX_CODE_WORDS];
   wii_recomp_emitter emitter;

   fixture_init(&fixture);
   load_guest(&fixture, program, WII_ARRAY_SIZE(program));
   wii_recomp_block block = discover_guest(&fixture);

   wii_recomp_emitter_init(&emitter, code, WII_ARRAY_SIZE(code));
   WII_CHECK(!wii_recomp_emit_block(&emitter, &block, NULL));
   WII_CHECK_U32((uint32_t) emitter.count, 0);

   fixture_free(&fixture);
}

WII_TEST(recomp_emit_reports_overflow)
{
   const uint32_t program[] = {
      0x38600029u, /* addi r3, r0, 41 */
      0x4E800020u, /* blr */
   };
   emit_fixture fixture;
   uint32_t code[3];
   wii_recomp_emitter emitter;

   fixture_init(&fixture);
   load_guest(&fixture, program, WII_ARRAY_SIZE(program));
   wii_recomp_block block = discover_guest(&fixture);

   wii_recomp_emitter_init(&emitter, code, WII_ARRAY_SIZE(code));
   WII_CHECK(!wii_recomp_emit_block(&emitter, &block, NULL));
   WII_CHECK_U32((uint32_t) emitter.count, 0);
   WII_CHECK(emitter.overflow);

   fixture_free(&fixture);
}
