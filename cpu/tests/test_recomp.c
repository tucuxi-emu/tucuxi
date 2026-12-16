/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "wii/recomp.h"

/*
 * Test encodings come from the PowerPC instruction formats, not from the
 * decoder under test. Comments name the instruction each word represents.
 */

typedef struct recomp_fixture
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
} recomp_fixture;

static void
fixture_init(recomp_fixture *fixture, const uint32_t *code, size_t count)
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
}

static void
fixture_free(recomp_fixture *fixture)
{
   free(fixture->mem1);
   free(fixture->mem2);
}

static wii_recomp_block
discover_code(recomp_fixture *fixture, size_t count)
{
   wii_recomp_block block;

   WII_CHECK(wii_recomp_discover(&fixture->memory, 0x80003100u, &block));
   WII_CHECK_U32(block.count, (uint32_t) count);
   return block;
}

WII_TEST(recomp_classifies_integer_and_compare)
{
   const uint32_t integers[] = {
      0x38600029u, /* addi r3, r0, 41 */
      0x3C808000u, /* lis r4, 0x8000 */
      0x1C640005u, /* mulli r3, r4, 5 */
      0x7C642A14u, /* add r3, r4, r5 */
      0x7C6400D0u, /* neg r3, r4 */
      0x60730010u, /* ori r3, r3, 0x10 */
      0x5483083Eu, /* rlwinm r3, r4, 1, 0, 31 */
   };
   const uint32_t compares[] = {
      0x2C030000u, /* cmpwi r3, 0 */
      0x7C032000u, /* cmpw r3, r4 */
      0x7C032040u, /* cmplw r3, r4 */
      0x7C600026u, /* mfcr r3 */
      0x7C6FF120u, /* mtcrf 0xff, r3 */
   };

   for (size_t i = 0; i < WII_ARRAY_SIZE(integers); i++) {
      WII_CHECK_U32((uint32_t) wii_recomp_classify(integers[i]),
                    (uint32_t) WII_RECOMP_KIND_INT);
   }
   for (size_t i = 0; i < WII_ARRAY_SIZE(compares); i++) {
      WII_CHECK_U32((uint32_t) wii_recomp_classify(compares[i]),
                    (uint32_t) WII_RECOMP_KIND_COMPARE);
   }
}

WII_TEST(recomp_classifies_memory)
{
   const uint32_t memory[] = {
      0x80640000u, /* lwz r3, 0(r4) */
      0x90610010u, /* stw r3, 0x10(r1) */
      0x7C64282Eu, /* lwzx r3, r4, r5 */
      0x7C64292Eu, /* stwx r3, r4, r5 */
      0xBB810000u, /* lmw r28, 0(r1) */
      0xBF810000u, /* stmw r28, 0(r1) */
      0x7C6424AAu, /* lswi r3, r4, 4 */
      0x7C602028u, /* lwarx r3, 0, r4 */
      0x7C60212Du, /* stwcx. r3, 0, r4 */
      0x7C0327ECu, /* dcbz r3, r4 */
   };

   for (size_t i = 0; i < WII_ARRAY_SIZE(memory); i++) {
      WII_CHECK_U32((uint32_t) wii_recomp_classify(memory[i]),
                    (uint32_t) WII_RECOMP_KIND_MEMORY);
   }
}

WII_TEST(recomp_classifies_system_and_float)
{
   const uint32_t system[] = {
      0x7C6802A6u, /* mflr r3 */
      0x7C6C42E6u, /* mftb r3 */
      0x4C000064u, /* rfi */
      0x44000002u, /* sc */
      0x7FE00008u, /* tw 31, 0, 0 */
      0x0FE00000u, /* twi 31, 0, 0 */
      0x7C0323ACu, /* dcbi r3, r4 */
      0x7C0004ACu, /* sync */
      0x4C00012Cu, /* isync */
   };
   const uint32_t floats[] = {
      0xFC22182Au, /* fadd f1, f2, f3 */
      0xC0240000u, /* lfs f1, 0(r4) */
      0xE0240000u, /* psq_l f1, 0(r4), 0, 0 */
   };

   for (size_t i = 0; i < WII_ARRAY_SIZE(system); i++) {
      WII_CHECK_U32((uint32_t) wii_recomp_classify(system[i]),
                    (uint32_t) WII_RECOMP_KIND_SYSTEM);
   }
   for (size_t i = 0; i < WII_ARRAY_SIZE(floats); i++) {
      WII_CHECK_U32((uint32_t) wii_recomp_classify(floats[i]),
                    (uint32_t) WII_RECOMP_KIND_FLOAT);
   }
}

WII_TEST(recomp_classifies_branches)
{
   const uint32_t branches[] = {
      0x48000010u, /* b +0x10 */
      0x48000021u, /* bl +0x20 */
      0x40820008u, /* bne +8 */
      0x4E800020u, /* blr */
      0x4E800420u, /* bctr */
      0x4E800421u, /* bctrl */
   };

   for (size_t i = 0; i < WII_ARRAY_SIZE(branches); i++) {
      WII_CHECK_U32((uint32_t) wii_recomp_classify(branches[i]),
                    (uint32_t) WII_RECOMP_KIND_BRANCH);
   }
}

WII_TEST(recomp_branch_targets_are_relative_and_absolute)
{
   uint32_t target = 0;

   WII_CHECK(wii_recomp_branch_target(0x48000010u, 0x80003100u, &target));
   WII_CHECK_U32(target, 0x80003110u);

   WII_CHECK(wii_recomp_branch_target(0x48000012u, 0x80003100u, &target));
   WII_CHECK_U32(target, 0x00000010u);

   WII_CHECK(wii_recomp_branch_target(0x40820008u, 0x80003104u, &target));
   WII_CHECK_U32(target, 0x8000310Cu);

   /* A negative displacement, b -8 from 0x80003110. */
   WII_CHECK(wii_recomp_branch_target(0x4BFFFFF8u, 0x80003110u, &target));
   WII_CHECK_U32(target, 0x80003108u);

   WII_CHECK(!wii_recomp_branch_target(0x4E800020u, 0x80003100u, &target));
   WII_CHECK(!wii_recomp_branch_target(0x4E800420u, 0x80003100u, &target));
   WII_CHECK(!wii_recomp_branch_target(0x38600029u, 0x80003100u, &target));
}

WII_TEST(recomp_block_ends_at_unconditional_branch)
{
   const uint32_t code[] = {
      0x38600029u, /* addi r3, r0, 41 */
      0x38630001u, /* addi r3, r3, 1 */
      0x48000010u, /* b +0x10 */
      0x38630002u, /* addi r3, r3, 2 (not in the block) */
   };
   recomp_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   wii_recomp_block block = discover_code(&fixture, 3);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_BRANCH);
   WII_CHECK_U32(block.next_pc, 0x8000310Cu);
   WII_CHECK(block.target_known);
   WII_CHECK_U32(block.target, 0x80003118u);
   WII_CHECK_U32((uint32_t) block.kinds[0], (uint32_t) WII_RECOMP_KIND_INT);

   fixture_free(&fixture);
}

WII_TEST(recomp_block_ends_at_conditional_branch)
{
   const uint32_t code[] = {
      0x80640000u, /* lwz r3, 0(r4) */
      0x2C030000u, /* cmpwi r3, 0 */
      0x40820008u, /* bne +8 */
      0x38600000u, /* addi r3, r0, 0 (fallthrough) */
   };
   recomp_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   wii_recomp_block block = discover_code(&fixture, 3);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_CONDITIONAL);
   WII_CHECK_U32(block.next_pc, 0x8000310Cu);
   WII_CHECK(block.target_known);
   WII_CHECK_U32(block.target, 0x80003110u);
   WII_CHECK_U32((uint32_t) block.kinds[1], (uint32_t) WII_RECOMP_KIND_COMPARE);
   WII_CHECK_U32((uint32_t) block.kinds[0], (uint32_t) WII_RECOMP_KIND_MEMORY);

   fixture_free(&fixture);
}

WII_TEST(recomp_block_ends_at_return_and_indirect_branches)
{
   const uint32_t return_code[] = { 0x4E800020u }; /* blr */
   const uint32_t indirect_code[] = { 0x4E800421u }; /* bctrl */
   recomp_fixture fixture;

   fixture_init(&fixture, return_code, WII_ARRAY_SIZE(return_code));
   {
      wii_recomp_block block = discover_code(&fixture, 1);
      WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_RETURN);
      WII_CHECK(!block.target_known);
   }
   fixture_free(&fixture);

   fixture_init(&fixture, indirect_code, WII_ARRAY_SIZE(indirect_code));
   {
      wii_recomp_block block = discover_code(&fixture, 1);
      WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_INDIRECT);
      WII_CHECK(!block.target_known);
   }
   fixture_free(&fixture);
}

WII_TEST(recomp_block_keeps_float)
{
   const uint32_t code[] = {
      0x38600029u, /* addi r3, r0, 41 */
      0x80640000u, /* lwz r3, 0(r4) */
      0xFC22182Au, /* fadd f1, f2, f3 */
      0xE0240000u, /* psq_l f1, 0(r4), 0, 0 */
      0x38630001u, /* addi r3, r3, 1 */
   };
   recomp_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   /* The word after the program is zero, an unknown encoding. */
   wii_recomp_block block = discover_code(&fixture, 5);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_EXTERNAL);
   WII_CHECK_U32(block.next_pc, 0x80003114u);
   WII_CHECK_U32(block.kinds[2], (uint32_t) WII_RECOMP_KIND_FLOAT);

   fixture_free(&fixture);
}

WII_TEST(recomp_block_keeps_harmless_system_and_ends_at_mtmsr)
{
   const uint32_t code[] = {
      0x38600029u, /* addi r3, r0, 41 */
      0x7C6802A6u, /* mflr r3 */
      0x7C0903A6u, /* mtctr r0 */
      0x7C600124u, /* mtmsr r3 */
      0x38630001u, /* addi r3, r3, 1 */
   };
   recomp_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   wii_recomp_block block = discover_code(&fixture, 4);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_SYSTEM);
   WII_CHECK_U32(block.next_pc, 0x80003110u);

   fixture_free(&fixture);
}

WII_TEST(recomp_system_instructions_that_end_blocks)
{
   const uint32_t ends[] = {
      0x44000002u, /* sc */
      0x4C000064u, /* rfi */
      0x7FE00008u, /* tw 31, 0, 0 */
      0x0FE00000u, /* twi 31, 0, 0 */
      0x7C600124u, /* mtmsr r3 */
      0x7C7603A6u, /* mtdec r3 */
      0x7C0323ACu, /* dcbi r3, r4 */
      0x7C001FACu, /* icbi 0, r3 */
   };
   const uint32_t continues[] = {
      0x7C6802A6u, /* mflr r3 */
      0x7C0803A6u, /* mtlr r0 */
      0x7C0903A6u, /* mtctr r0 */
      0x7C70E3A6u, /* mtspr GQR0, r3 */
      0x7C6C42E6u, /* mftb r3 */
      0x7C0004ACu, /* sync */
      0x4C00012Cu, /* isync */
   };

   for (size_t i = 0; i < WII_ARRAY_SIZE(ends); i++) {
      WII_CHECK(wii_recomp_ends_block(ends[i]));
   }
   for (size_t i = 0; i < WII_ARRAY_SIZE(continues); i++) {
      WII_CHECK(!wii_recomp_ends_block(continues[i]));
   }
}

WII_TEST(recomp_block_empty_at_unknown_instruction)
{
   const uint32_t code[] = { 0x00000000u }; /* invalid opcode 0 */
   recomp_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   wii_recomp_block block;
   memset(&block, 0xA5, sizeof(block));
   WII_CHECK(!wii_recomp_discover(&fixture.memory, 0x80003100u, &block));
   WII_CHECK_U32(block.count, 0);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_EXTERNAL);
   WII_CHECK_U32(block.next_pc, 0x80003100u);

   fixture_free(&fixture);
}

WII_TEST(recomp_op_keys_and_names)
{
   /* Same operation, different operands: same key. */
   WII_CHECK_U32(wii_recomp_op_key(0xFC22182Au), wii_recomp_op_key(0xFCA5302Au));
   /* Record forms are distinct operations. */
   WII_CHECK(wii_recomp_op_key(0x7C632214u) != wii_recomp_op_key(0x7C632215u));
   /* D-form low bits are displacement, not a record bit. */
   WII_CHECK_U32(wii_recomp_op_key(0x80640000u), wii_recomp_op_key(0x80640001u));

   WII_CHECK(strcmp(wii_recomp_name(0xFC22182Au), "fadd") == 0);
   WII_CHECK(strcmp(wii_recomp_name(0xEC22182Au), "fadds") == 0);
   WII_CHECK(strcmp(wii_recomp_name(0xEC2208FAu), "fmadds") == 0);
   WII_CHECK(strcmp(wii_recomp_name(0x102208FAu), "ps_madd") == 0);
   WII_CHECK(strcmp(wii_recomp_name(0x102214A0u), "ps_merge10") == 0);
   WII_CHECK(strcmp(wii_recomp_name(0xE0240000u), "psq_l") == 0);
   WII_CHECK(strcmp(wii_recomp_name(0x7C632215u), "add.") == 0);
   WII_CHECK(strcmp(wii_recomp_name(0x7C6802A6u), "mfspr") == 0);
   WII_CHECK(strcmp(wii_recomp_name(0x4CC63182u), "crxor") == 0);
   WII_CHECK(strcmp(wii_recomp_name(0x00000000u), "?") == 0);
}

WII_TEST(recomp_block_limit_is_bounded)
{
   uint32_t code[WII_RECOMP_MAX_BLOCK + 8];

   for (size_t i = 0; i < WII_ARRAY_SIZE(code); i++) {
      code[i] = 0x38630001u; /* addi r3, r3, 1 */
   }

   recomp_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   wii_recomp_block block = discover_code(&fixture, WII_RECOMP_MAX_BLOCK);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_LIMIT);
   WII_CHECK_U32(block.next_pc,
                 0x80003100u + (uint32_t) WII_RECOMP_MAX_BLOCK * 4u);

   fixture_free(&fixture);
}

WII_TEST(recomp_block_stops_at_unreadable_memory)
{
   recomp_fixture fixture;
   fixture_init(&fixture, NULL, 0);
   WII_CHECK(wii_mem_write(&fixture.memory, 0x800FFFFCu, 4, 0x38600029u));

   wii_recomp_block block;
   WII_CHECK(wii_recomp_discover(&fixture.memory, 0x800FFFFCu, &block));
   WII_CHECK_U32(block.count, 1);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_UNREADABLE);
   WII_CHECK_U32(block.next_pc, 0x80100000u);

   fixture_free(&fixture);
}

WII_TEST(recomp_block_rejects_unaligned_start)
{
   const uint32_t code[] = { 0x38600029u };
   recomp_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   wii_recomp_block block;
   WII_CHECK(!wii_recomp_discover(&fixture.memory, 0x80003102u, &block));
   WII_CHECK_U32(block.count, 0);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_UNALIGNED);

   fixture_free(&fixture);
}

WII_TEST(recomp_block_stops_before_unknown_encoding)
{
   const uint32_t code[] = {
      0x38600029u, /* addi r3, r0, 41 */
      0x00000000u, /* invalid opcode 0 */
   };
   recomp_fixture fixture;
   fixture_init(&fixture, code, WII_ARRAY_SIZE(code));

   wii_recomp_block block = discover_code(&fixture, 1);
   WII_CHECK_U32((uint32_t) block.end, (uint32_t) WII_RECOMP_END_EXTERNAL);

   fixture_free(&fixture);
}

WII_TEST(recomp_end_names_are_stable)
{
   WII_CHECK(strcmp(wii_recomp_end_name(WII_RECOMP_END_BRANCH), "branch") == 0);
   WII_CHECK(strcmp(wii_recomp_end_name(WII_RECOMP_END_RETURN), "return") == 0);
   WII_CHECK(strcmp(wii_recomp_end_name(WII_RECOMP_END_EXTERNAL),
                    "external") == 0);
   WII_CHECK(strcmp(wii_recomp_end_name(WII_RECOMP_END_UNREADABLE),
                    "unreadable") == 0);
}
