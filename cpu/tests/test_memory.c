/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "wii/memory.h"

typedef struct mmio_state
{
   uint32_t last_address;
   unsigned last_size;
   bool last_write;
   uint32_t last_value;
   bool allow;
} mmio_state;

static bool
mmio_hook(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value)
{
   mmio_state *state = ctx;
   state->last_address = address;
   state->last_size = size;
   state->last_write = write;
   if (write) {
      state->last_value = *value;
   } else {
      *value = 0xAABBCCDDu;
   }
   return state->allow;
}

typedef struct test_memory
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
} test_memory;

static void
test_memory_setup(test_memory *setup)
{
   setup->mem1 = calloc(1, 0x100000);
   setup->mem2 = calloc(1, 0x100000);
   WII_CHECK(setup->mem1 != NULL);
   WII_CHECK(setup->mem2 != NULL);
   WII_CHECK(wii_memory_init(&setup->memory, setup->mem1, 0x100000,
                             setup->mem2, 0x100000));
}

static void
test_memory_teardown(test_memory *setup)
{
   free(setup->mem1);
   free(setup->mem2);
}

WII_TEST(memory_cached_and_uncached_aliases)
{
   test_memory setup;
   test_memory_setup(&setup);

   WII_CHECK(wii_mem_write(&setup.memory, WII_MEM1_BASE, 4, 0x11223344u));
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&setup.memory, WII_MEM1_UNC_BASE, 4, &value));
   WII_CHECK_U32(value, 0x11223344u);

   WII_CHECK(wii_mem_write(&setup.memory, WII_MEM1_UNC_BASE + 4, 4, 0x55667788u));
   WII_CHECK(wii_mem_read(&setup.memory, WII_MEM1_BASE + 4, 4, &value));
   WII_CHECK_U32(value, 0x55667788u);

   WII_CHECK(wii_mem_write(&setup.memory, WII_MEM2_BASE, 4, 0x99AABBCCu));
   WII_CHECK(wii_mem_read(&setup.memory, WII_MEM2_UNC_BASE, 4, &value));
   WII_CHECK_U32(value, 0x99AABBCCu);

   WII_CHECK(wii_mem_write(&setup.memory, WII_MEM2_UNC_BASE + 4, 4, 0xDDEEFF00u));
   WII_CHECK(wii_mem_read(&setup.memory, WII_MEM2_BASE + 4, 4, &value));
   WII_CHECK_U32(value, 0xDDEEFF00u);

   test_memory_teardown(&setup);
}

WII_TEST(memory_byte_order)
{
   test_memory setup;
   test_memory_setup(&setup);

   const uint8_t bytes[4] = { 0x12, 0x34, 0x56, 0x78 };
   WII_CHECK(wii_mem_write_bytes(&setup.memory, WII_MEM1_BASE, bytes, sizeof(bytes)));

   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&setup.memory, WII_MEM1_BASE, 4, &value));
   WII_CHECK_U32(value, 0x12345678u);

   WII_CHECK(wii_mem_write(&setup.memory, WII_MEM1_BASE + 4, 4, 0xCAFEBABEu));
   uint8_t check[4];
   WII_CHECK(wii_mem_read_bytes(&setup.memory, WII_MEM1_BASE + 4, check, sizeof(check)));
   WII_CHECK(check[0] == 0xCA);
   WII_CHECK(check[1] == 0xFE);
   WII_CHECK(check[2] == 0xBA);
   WII_CHECK(check[3] == 0xBE);

   test_memory_teardown(&setup);
}

WII_TEST(memory_low_physical_aliases)
{
   test_memory setup;
   test_memory_setup(&setup);

   WII_CHECK(wii_mem_write(&setup.memory, 0x80000010u, 4, 0xCAFEBABEu));
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&setup.memory, 0x00000010u, 4, &value));
   WII_CHECK_U32(value, 0xCAFEBABEu);

   WII_CHECK(wii_mem_write(&setup.memory, 0x90000020u, 4, 0x12345678u));
   WII_CHECK(wii_mem_read(&setup.memory, 0x10000020u, 4, &value));
   WII_CHECK_U32(value, 0x12345678u);

   test_memory_teardown(&setup);
}

WII_TEST(memory_bounds_fault)
{
   test_memory setup;
   test_memory_setup(&setup);

   uint32_t value;
   WII_CHECK(!wii_mem_read(&setup.memory, WII_MEM1_BASE + 0x100000, 4, &value));
   WII_CHECK(!wii_mem_read(&setup.memory, WII_MEM2_BASE + 0x100000, 4, &value));
   WII_CHECK(!wii_mem_read(&setup.memory, 0x70000000u, 4, &value));
   WII_CHECK(!wii_mem_write(&setup.memory, 0x70000000u, 4, 0));

   test_memory_teardown(&setup);
}

WII_TEST(memory_mmio_hook)
{
   test_memory setup;
   test_memory_setup(&setup);

   mmio_state state = { 0 };
   state.allow = true;
   setup.memory.mmio = mmio_hook;
   setup.memory.mmio_ctx = &state;

   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&setup.memory, WII_MMIO_HOLLYWOOD + 0x800000, 4, &value));
   WII_CHECK_U32(value, 0xAABBCCDDu);
   WII_CHECK_U32(state.last_address, WII_MMIO_HOLLYWOOD + 0x800000);
   WII_CHECK(state.last_size == 4);
   WII_CHECK(!state.last_write);

   WII_CHECK(wii_mem_write(&setup.memory, WII_MMIO_BROADWAY, 2, 0x1234u));
   WII_CHECK(state.last_write);
   WII_CHECK(state.last_size == 2);
   WII_CHECK_U32(state.last_value, 0x1234u);

   state.allow = false;
   WII_CHECK(!wii_mem_read(&setup.memory, WII_MMIO_HOLLYWOOD, 1, &value));

   test_memory_teardown(&setup);
}

/* The whole 0xCD800000 Hollywood block reaches the MMIO handler, not only the
 * IPC and GPIO registers: boot programs touch others (e.g. 0xCD800018), and
 * an unmodelled one must behave as in the permissive Wii U build. */
WII_TEST(memory_hollywood_alias_block_reaches_mmio)
{
   test_memory setup;
   test_memory_setup(&setup);

   mmio_state state = { 0 };
   state.allow = true;
   setup.memory.mmio = mmio_hook;
   setup.memory.mmio_ctx = &state;

   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&setup.memory, 0xCD800018u, 4, &value));
   WII_CHECK_U32(state.last_address, 0xCD800018u);
   WII_CHECK(wii_mem_write(&setup.memory, 0xCD8003FCu, 4, 1u));
   WII_CHECK_U32(state.last_address, 0xCD8003FCu);
   WII_CHECK(wii_mem_is_mapped(&setup.memory, 0xCD800000u + WII_MMIO_SIZE - 4u, 4));
   WII_CHECK(!wii_mem_is_mapped(&setup.memory, 0xCD800000u + WII_MMIO_SIZE, 4));

   state.allow = false;
   setup.memory.permissive_mmio = true;
   value = 0xFFFFFFFFu;
   WII_CHECK(wii_mem_read(&setup.memory, 0xCD800018u, 4, &value));
   WII_CHECK_U32(value, 0u);

   test_memory_teardown(&setup);
}

WII_TEST(memory_init_validation)
{
   uint8_t buffer[16];
   wii_memory memory;
   WII_CHECK(!wii_memory_init(NULL, buffer, 16, buffer, 16));
   WII_CHECK(!wii_memory_init(&memory, NULL, 16, buffer, 16));
   WII_CHECK(!wii_memory_init(&memory, buffer, 0, buffer, 16));
   WII_CHECK(!wii_memory_init(&memory, buffer, WII_MEM1_SIZE + 1, buffer, 16));
}

WII_TEST(memory_bulk_rejects_invalid_host_buffers)
{
   test_memory setup;
   test_memory_setup(&setup);
   uint8_t byte = 0;

   WII_CHECK(!wii_mem_read_bytes(NULL, WII_MEM1_BASE, &byte, 1));
   WII_CHECK(!wii_mem_read_bytes(&setup.memory, WII_MEM1_BASE, NULL, 1));
   WII_CHECK(!wii_mem_write_bytes(&setup.memory, WII_MEM1_BASE, NULL, 1));
   WII_CHECK(!wii_mem_zero(NULL, WII_MEM1_BASE, 0));
   WII_CHECK(wii_mem_read_bytes(&setup.memory, WII_MEM1_BASE, NULL, 0));
   WII_CHECK(wii_mem_write_bytes(&setup.memory, WII_MEM1_BASE, NULL, 0));

   test_memory_teardown(&setup);
}

WII_TEST(memory_mapping_status_requires_mmio_handler)
{
   test_memory setup;
   test_memory_setup(&setup);

   WII_CHECK(!wii_mem_is_mapped(&setup.memory, WII_MMIO_HOLLYWOOD, 4));
   mmio_state state = { 0 };
   setup.memory.mmio = mmio_hook;
   setup.memory.mmio_ctx = &state;
   WII_CHECK(wii_mem_is_mapped(&setup.memory, WII_MMIO_HOLLYWOOD, 4));
   WII_CHECK(!wii_mem_is_mapped(&setup.memory,
                                WII_MMIO_HOLLYWOOD + WII_MMIO_SIZE, 4));

   test_memory_teardown(&setup);
}

WII_TEST(memory_direct_ram_covers_the_program_windows_only)
{
   test_memory setup;
   test_memory_setup(&setup);
   wii_memory *memory = &setup.memory;
   const uint32_t mem1_end = (uint32_t) memory->mem1_size;
   const uint32_t mem2_end = (uint32_t) memory->mem2_size;

   for (uint32_t uncached = 0; uncached <= 0x40000000u; uncached += 0x40000000u) {
      const uint32_t mem1 = WII_MEM1_BASE + uncached;
      const uint32_t mem2 = WII_MEM2_BASE + uncached;
      for (uint32_t size = 1; size <= 4; size *= 2) {
         WII_CHECK(wii_mem_ram(memory, mem1, size) == memory->mem1);
         WII_CHECK(wii_mem_ram(memory, mem2, size) == memory->mem2);
         WII_CHECK(wii_mem_ram(memory, mem1 + mem1_end - size, size) ==
                   memory->mem1 + mem1_end - size);
         WII_CHECK(wii_mem_ram(memory, mem2 + mem2_end - size, size) ==
                   memory->mem2 + mem2_end - size);
         /* One byte past the end, and the byte before the start. */
         WII_CHECK(wii_mem_ram(memory, mem1 + mem1_end - size + 1u, size) == NULL);
         WII_CHECK(wii_mem_ram(memory, mem2 + mem2_end - size + 1u, size) == NULL);
         WII_CHECK(wii_mem_ram(memory, mem1 - 1u, size) == NULL);
         WII_CHECK(wii_mem_ram(memory, mem2 - 1u, size) == NULL);
      }
   }

   /* Left to wii_mem_read(): physical addresses, MMIO, the locked cache. */
   WII_CHECK(wii_mem_ram(memory, 0, 4) == NULL);
   WII_CHECK(wii_mem_ram(memory, 0x10000000u, 4) == NULL);
   WII_CHECK(wii_mem_ram(memory, 0x40000000u, 4) == NULL);
   WII_CHECK(wii_mem_ram(memory, WII_MMIO_BROADWAY, 4) == NULL);
   WII_CHECK(wii_mem_ram(memory, WII_MMIO_HOLLYWOOD, 4) == NULL);
   WII_CHECK(wii_mem_ram(memory, WII_LOCKED_CACHE_BASE, 4) == NULL);
   WII_CHECK(wii_mem_ram(memory, 0xFFFFFFFFu, 4) == NULL);

   test_memory_teardown(&setup);
}

WII_TEST(memory_unaligned_values_are_big_endian)
{
   test_memory setup;
   test_memory_setup(&setup);
   uint32_t value = 0;

   WII_CHECK(wii_mem_write(&setup.memory, WII_MEM1_BASE + 1u, 4, 0x11223344u));
   WII_CHECK(setup.memory.mem1[1] == 0x11u && setup.memory.mem1[4] == 0x44u);
   WII_CHECK(wii_mem_read(&setup.memory, WII_MEM1_BASE + 1u, 4, &value));
   WII_CHECK_U32(value, 0x11223344u);
   WII_CHECK(wii_mem_write(&setup.memory, WII_MEM1_BASE + 7u, 2, 0xAABBCCDDu));
   WII_CHECK(setup.memory.mem1[7] == 0xCCu && setup.memory.mem1[8] == 0xDDu);
   WII_CHECK(wii_mem_read(&setup.memory, WII_MEM1_BASE + 7u, 2, &value));
   WII_CHECK_U32(value, 0xCCDDu);

   test_memory_teardown(&setup);
}

/* Whole ranges are copied at once; the ends of a bank must not be passed, and
 * registers must still see one access per byte. */
static unsigned s_byte_accesses;

static bool
count_bytes(void *ctx, uint32_t address, unsigned size, bool is_write, uint32_t *value)
{
   (void) ctx;
   WII_CHECK_U32(size, 1u);
   s_byte_accesses++;
   if (!is_write) {
      *value = address & 0xFFu;
   }
   return true;
}

WII_TEST(memory_bulk_copies_stop_at_the_end_of_a_bank)
{
   test_memory setup;
   test_memory_setup(&setup);
   wii_memory *memory = &setup.memory;
   const uint32_t size = (uint32_t) memory->mem1_size;
   const uint32_t tail = WII_MEM1_BASE + size - 4u;
   uint8_t in[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
   uint8_t out[8] = { 0 };

   /* Through three aliases of the same bytes. */
   WII_CHECK(wii_mem_write_bytes(memory, WII_MEM1_BASE + 0x101u, in, 8));
   WII_CHECK(wii_mem_read_bytes(memory, 0x101u, out, 8));
   WII_CHECK(memcmp(in, out, 8) == 0);
   WII_CHECK(wii_mem_zero(memory, WII_MEM1_UNC_BASE + 0x102u, 6));
   WII_CHECK(memory->mem1[0x101] == 1u && memory->mem1[0x102] == 0u &&
             memory->mem1[0x107] == 0u && memory->mem1[0x108] == 8u);

   /* Up to the last byte, then past it: what fits is still moved. */
   WII_CHECK(wii_mem_write_bytes(memory, tail, in, 4));
   WII_CHECK(memory->mem1[size - 1u] == 4u);
   WII_CHECK(!wii_mem_write_bytes(memory, tail, in + 4, 8 - 3));
   WII_CHECK(memory->mem1[size - 1u] == 8u);
   memset(out, 0, sizeof(out));
   WII_CHECK(!wii_mem_read_bytes(memory, tail, out, 5));
   WII_CHECK(out[3] == 8u && out[4] == 0u);
   WII_CHECK(!wii_mem_zero(memory, tail, 5));
   WII_CHECK(memory->mem1[size - 1u] == 0u);

   WII_CHECK(wii_mem_host(memory, tail, 4) == memory->mem1 + size - 4u);
   WII_CHECK(wii_mem_host(memory, tail, 5) == NULL);
   WII_CHECK(wii_mem_host(memory, WII_MMIO_HOLLYWOOD, 4) == NULL);
   WII_CHECK(wii_mem_host(memory, WII_LOCKED_CACHE_BASE, 4) == NULL);
   WII_CHECK(wii_mem_host(memory, 0xFFFFFFFCu, 8) == NULL);

   memory->mmio = count_bytes;
   s_byte_accesses = 0;
   WII_CHECK(wii_mem_read_bytes(memory, WII_MMIO_HOLLYWOOD + 4u, out, 4));
   WII_CHECK(out[0] == 4u && out[3] == 7u);
   WII_CHECK(wii_mem_write_bytes(memory, WII_MMIO_HOLLYWOOD + 4u, in, 4));
   WII_CHECK_U32(s_byte_accesses, 8u);
   memory->mmio = NULL;

   test_memory_teardown(&setup);
}

WII_TEST(memory_knows_which_pages_were_written)
{
   test_memory setup;
   test_memory_setup(&setup);
   const uint8_t bytes[2] = { 1, 2 };

   uint32_t epoch = wii_mem_next_epoch(&setup.memory);
   WII_CHECK(!wii_mem_written_since(&setup.memory, 0x00004000u, 0x3000u, epoch));

   /* A device's bytes over a page boundary mark both pages, through any alias. */
   WII_CHECK(wii_mem_write_bytes(&setup.memory, 0x80004FFFu, bytes, 2));
   WII_CHECK(wii_mem_written_since(&setup.memory, 0x00004000u, 32u, epoch));
   WII_CHECK(wii_mem_written_since(&setup.memory, 0xC0005000u, 32u, epoch));
   WII_CHECK(wii_mem_written_since(&setup.memory, 0x00003000u, 0x4000u, epoch));
   WII_CHECK(!wii_mem_written_since(&setup.memory, 0x00003000u, 0x1000u, epoch));
   WII_CHECK(!wii_mem_written_since(&setup.memory, 0x00006000u, 0x1000u, epoch));

   /* The next epoch starts clean. */
   epoch = wii_mem_next_epoch(&setup.memory);
   WII_CHECK(!wii_mem_written_since(&setup.memory, 0x00004000u, 0x2000u, epoch));

   /* MEM2 has pages of its own. */
   wii_mem_note_write(&setup.memory, 0x90004000u, 32u);
   WII_CHECK(wii_mem_written_since(&setup.memory, 0x10004000u, 32u, epoch));
   WII_CHECK(!wii_mem_written_since(&setup.memory, 0x00004000u, 32u, epoch));

   /* Nothing is known about other addresses, nor past the end of a bank. */
   WII_CHECK(wii_mem_written_since(&setup.memory, 0x0D000000u, 32u, epoch));
   WII_CHECK(wii_mem_written_since(&setup.memory, 0x017FFFE0u, 64u, epoch));
   WII_CHECK(wii_mem_written_since(&setup.memory, 0x13FFFFE0u, 64u, epoch));
   wii_mem_note_write(&setup.memory, 0x0D000000u, 32u);

   test_memory_teardown(&setup);
}
