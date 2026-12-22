/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "wii/cpu.h"
#include "wii/recomp.h"
#include "wii/recomp_emit.h"
#include "wii/recomp_mem.h"

typedef struct mem_fixture
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_cpu cpu;
} mem_fixture;

static void
fixture_init(mem_fixture *fixture)
{
   fixture->mem1 = calloc(1, 0x100000);
   fixture->mem2 = calloc(1, 0x100000);
   WII_CHECK(fixture->mem1 != NULL);
   WII_CHECK(fixture->mem2 != NULL);
   WII_CHECK(wii_memory_init(&fixture->memory, fixture->mem1, 0x100000,
                             fixture->mem2, 0x100000));
   wii_cpu_init(&fixture->cpu, &fixture->memory, 0x80003100u);
}

static void
fixture_free(mem_fixture *fixture)
{
   free(fixture->mem1);
   free(fixture->mem2);
}

static bool
contains_word(const uint32_t *words, size_t count, uint32_t expected)
{
   for (size_t i = 0; i < count; i++) {
      if (words[i] == expected) {
         return true;
      }
   }
   return false;
}

WII_TEST(recomp_memory_helpers_round_trip)
{
   mem_fixture fixture;
   fixture_init(&fixture);

   WII_CHECK(wii_recomp_store(&fixture.cpu, 0x80001000u, 4, 0x11223344u));
   WII_CHECK(wii_recomp_load(&fixture.cpu, 0x80001000u, 4, false, 3));
   WII_CHECK_U32(fixture.cpu.gpr[3], 0x11223344u);

   WII_CHECK(wii_recomp_store(&fixture.cpu, 0x80001004u, 2, 0xFFFFu));
   WII_CHECK(wii_recomp_load(&fixture.cpu, 0x80001004u, 2, false, 4));
   WII_CHECK_U32(fixture.cpu.gpr[4], 0x0000FFFFu);
   WII_CHECK(wii_recomp_load(&fixture.cpu, 0x80001004u, 2, true, 5));
   WII_CHECK_U32(fixture.cpu.gpr[5], 0xFFFFFFFFu);

   WII_CHECK(wii_recomp_store(&fixture.cpu, 0x80001005u, 1, 0x80u));
   WII_CHECK(wii_recomp_load(&fixture.cpu, 0x80001005u, 1, true, 6));
   WII_CHECK_U32(fixture.cpu.gpr[6], 0xFFFFFF80u);

   fixture_free(&fixture);
}

WII_TEST(recomp_memory_helper_fault_in_harness_mode)
{
   mem_fixture fixture;
   fixture_init(&fixture);

   WII_CHECK(!wii_recomp_load(&fixture.cpu, 0x81000000u, 4, false, 3));
   WII_CHECK_U32((uint32_t) fixture.cpu.halt, (uint32_t) WII_HALT_MEMORY_FAULT);

   fixture.cpu.halt = WII_HALT_NONE;
   WII_CHECK(!wii_recomp_store(&fixture.cpu, 0x81000000u, 4, 1));
   WII_CHECK_U32((uint32_t) fixture.cpu.halt, (uint32_t) WII_HALT_MEMORY_FAULT);

   fixture_free(&fixture);
}

WII_TEST(recomp_memory_helper_fault_in_guest_mode)
{
   mem_fixture fixture;
   fixture_init(&fixture);
   wii_cpu_set_guest_mode(&fixture.cpu, true);
   fixture.cpu.pc = 0x80003100u;

   WII_CHECK(!wii_recomp_load(&fixture.cpu, 0x81000000u, 4, false, 3));
   WII_CHECK_U32(fixture.cpu.exception_count, 1u);
   WII_CHECK_U32(fixture.cpu.dar, 0x81000000u);
   WII_CHECK((fixture.cpu.dsisr & WII_DSISR_NOT_FOUND) != 0);
   WII_CHECK_U32(fixture.cpu.srr0, 0x80003100u);

   fixture_free(&fixture);
}

WII_TEST(recomp_memory_emitter_accepts_supported_block)
{
   const uint32_t program[] = {
      0x80640000u, /* lwz r3, 0(r4) */
      0x90640004u, /* stw r3, 4(r4) */
      0x88A40001u, /* lbz r5, 1(r4) */
      0x4E800020u, /* blr */
   };
   const wii_recomp_ops ops = { 0x02000000u, 0x02000100u, 0, 0, 0, 0, 0, 0 };
   mem_fixture fixture;
   uint32_t code[WII_RECOMP_MAX_CODE_WORDS];
   wii_recomp_emitter emitter;
   wii_recomp_block block;

   fixture_init(&fixture);
   for (size_t i = 0; i < WII_ARRAY_SIZE(program); i++) {
      WII_CHECK(wii_mem_write(&fixture.memory, 0x80003100u + (uint32_t) i * 4,
                              4, program[i]));
   }
   WII_CHECK(wii_recomp_discover(&fixture.memory, 0x80003100u, &block));

   wii_recomp_emitter_init(&emitter, code, WII_ARRAY_SIZE(code));
   WII_CHECK(wii_recomp_emit_block(&emitter, &block, &ops));
   WII_CHECK_U32((uint32_t) emitter.overflow, 0);
   WII_CHECK(emitter.count > 0);
   /* The load helper must receive the register number, not its old value. */
   WII_CHECK(contains_word(code, emitter.count, 0x38E00003u)); /* li r7, 3 */
   WII_CHECK(contains_word(code, emitter.count, 0x38E00005u)); /* li r7, 5 */

   fixture_free(&fixture);
}

WII_TEST(recomp_memory_emitter_requires_ops)
{
   const uint32_t program[] = {
      0x80640000u, /* lwz r3, 0(r4) */
      0x4E800020u, /* blr */
   };
   mem_fixture fixture;
   uint32_t code[WII_RECOMP_MAX_CODE_WORDS];
   wii_recomp_emitter emitter;
   wii_recomp_block block;

   fixture_init(&fixture);
   for (size_t i = 0; i < WII_ARRAY_SIZE(program); i++) {
      WII_CHECK(wii_mem_write(&fixture.memory, 0x80003100u + (uint32_t) i * 4,
                              4, program[i]));
   }
   WII_CHECK(wii_recomp_discover(&fixture.memory, 0x80003100u, &block));

   wii_recomp_emitter_init(&emitter, code, WII_ARRAY_SIZE(code));
   WII_CHECK(!wii_recomp_emit_block(&emitter, &block, NULL));
   WII_CHECK_U32((uint32_t) emitter.count, 0);

   fixture_free(&fixture);
}

WII_TEST(recomp_memory_emitter_accepts_indexed_block)
{
   const uint32_t program[] = {
      0x7C64282Eu, /* lwzx r3, r4, r5 */
      0x7C64292Eu, /* stwx r3, r4, r5 */
      0x4E800020u, /* blr */
   };
   const wii_recomp_ops ops = { 0x02000000u, 0x02000100u, 0, 0, 0, 0, 0, 0 };
   mem_fixture fixture;
   uint32_t code[WII_RECOMP_MAX_CODE_WORDS];
   wii_recomp_emitter emitter;
   wii_recomp_block block;

   fixture_init(&fixture);
   for (size_t i = 0; i < WII_ARRAY_SIZE(program); i++) {
      WII_CHECK(wii_mem_write(&fixture.memory, 0x80003100u + (uint32_t) i * 4,
                              4, program[i]));
   }
   WII_CHECK(wii_recomp_discover(&fixture.memory, 0x80003100u, &block));

   wii_recomp_emitter_init(&emitter, code, WII_ARRAY_SIZE(code));
   WII_CHECK(wii_recomp_emit_block(&emitter, &block, &ops));
   WII_CHECK(emitter.count > 0);

   fixture_free(&fixture);
}

WII_TEST(recomp_ram_table_maps_whole_aligned_pages_of_ram)
{
   static uint32_t table[WII_RECOMP_RAM_ENTRIES];
   wii_memory memory = { 0 };
   unsigned mapped = 0;

   memory.mem1_size = WII_MEM1_SIZE;
   memory.mem2_size = WII_MEM2_SIZE - 0x100000u; /* the last page is partial */
   memset(table, 0xFF, sizeof(table));
   wii_recomp_ram_table_init(table, &memory, 0x11000000u, 0x20000000u);

   WII_CHECK_U32(0x80001234u + table[0x80001234u >> 23], 0x11001234u);
   WII_CHECK_U32(0x817FFFFCu + table[0x817FFFFCu >> 23], 0x127FFFFCu);
   WII_CHECK_U32(0xC0800000u + table[0xC0800000u >> 23], 0x11800000u);
   WII_CHECK_U32(0x90000000u + table[0x90000000u >> 23], 0x20000000u);
   WII_CHECK_U32(0xD37FFFFCu + table[0xD37FFFFCu >> 23], 0x237FFFFCu);
   WII_CHECK_U32(table[0x81800000u >> 23], 0);
   WII_CHECK_U32(table[0x93800000u >> 23], 0);
   for (unsigned i = 0; i < WII_RECOMP_RAM_ENTRIES; i++) {
      mapped += table[i] != 0;
   }
   WII_CHECK_U32(mapped, 2u * (3u + 7u));
}
