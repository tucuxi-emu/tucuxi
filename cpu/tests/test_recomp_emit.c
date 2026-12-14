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
   WII_CHECK(wii_recomp_emit_block(&emitter, block));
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

WII_TEST(recomp_emit_rejects_memory_and_conditional_blocks)
{
   const uint32_t memory_program[] = {
      0x80640000u, /* lwz r3, 0(r4) */
      0x4E800020u, /* blr */
   };
   const uint32_t branch_program[] = {
      0x40820008u, /* bne +8 */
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
      WII_CHECK(!wii_recomp_emit_block(&emitter, &block));
      WII_CHECK_U32((uint32_t) emitter.count, 0);
      WII_CHECK(!emitter.overflow);
   }

   load_guest(&fixture, branch_program, WII_ARRAY_SIZE(branch_program));
   {
      wii_recomp_block block = discover_guest(&fixture);
      WII_CHECK_U32((uint32_t) block.end,
                    (uint32_t) WII_RECOMP_END_CONDITIONAL);
      wii_recomp_emitter_init(&emitter, code, WII_ARRAY_SIZE(code));
      WII_CHECK(!wii_recomp_emit_block(&emitter, &block));
      WII_CHECK_U32((uint32_t) emitter.count, 0);
   }

   fixture_free(&fixture);
}

WII_TEST(recomp_emit_rejects_record_forms)
{
   const uint32_t program[] = {
      0x7C642039u, /* and. r3, r4, r5 */
      0x4E800020u, /* blr */
   };
   emit_fixture fixture;
   uint32_t code[WII_RECOMP_MAX_CODE_WORDS];
   wii_recomp_emitter emitter;

   fixture_init(&fixture);
   load_guest(&fixture, program, WII_ARRAY_SIZE(program));
   wii_recomp_block block = discover_guest(&fixture);

   wii_recomp_emitter_init(&emitter, code, WII_ARRAY_SIZE(code));
   WII_CHECK(!wii_recomp_emit_block(&emitter, &block));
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
   WII_CHECK(!wii_recomp_emit_block(&emitter, &block));
   WII_CHECK_U32((uint32_t) emitter.count, 0);
   WII_CHECK(emitter.overflow);

   fixture_free(&fixture);
}
