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

/* The fast path treats a region as [base, base + size); an access that starts
 * inside it but ends past the end must fault, not read the next region. */
WII_TEST(memory_access_at_region_end)
{
   test_memory setup;
   test_memory_setup(&setup);
   uint32_t value = 0;

   const uint32_t last_word = WII_MEM1_BASE + 0x100000u - 4u;
   WII_CHECK(wii_mem_write(&setup.memory, last_word, 4, 0x11223344u));
   WII_CHECK(wii_mem_read(&setup.memory, last_word, 4, &value));
   WII_CHECK_U32(value, 0x11223344u);

   /* One byte further is outside MEM1, and MEM2 starts at another base. */
   WII_CHECK(!wii_mem_read(&setup.memory, last_word + 1u, 4, &value));
   WII_CHECK(!wii_mem_write(&setup.memory, last_word + 2u, 4, 0));

   /* A four-byte load at the last byte cannot be satisfied by the next byte. */
   WII_CHECK(wii_mem_read(&setup.memory, last_word + 3u, 1, &value));
   WII_CHECK(!wii_mem_read(&setup.memory, last_word + 3u, 2, &value));

   test_memory_teardown(&setup);
}

WII_TEST(memory_unaligned_word_access)
{
   test_memory setup;
   test_memory_setup(&setup);
   uint32_t value = 0;

   WII_CHECK(wii_mem_write(&setup.memory, WII_MEM1_BASE + 3u, 4, 0xDEADBEEFu));
   WII_CHECK(wii_mem_read(&setup.memory, WII_MEM1_BASE + 3u, 4, &value));
   WII_CHECK_U32(value, 0xDEADBEEFu);

   /* Big-endian: the first byte sits at the lowest address. */
   WII_CHECK_U32(setup.mem1[3], 0xDEu);
   WII_CHECK_U32(setup.mem1[6], 0xEFu);

   WII_CHECK(wii_mem_write(&setup.memory, WII_MEM1_BASE + 1u, 2, 0xABCDu));
   WII_CHECK(wii_mem_read(&setup.memory, WII_MEM1_BASE + 1u, 2, &value));
   WII_CHECK_U32(value, 0xABCDu);

   test_memory_teardown(&setup);
}

WII_TEST(memory_bulk_span_inside_ram)
{
   test_memory setup;
   test_memory_setup(&setup);
   uint8_t in[16];
   uint8_t out[16];

   for (unsigned i = 0; i < sizeof(in); i++) {
      in[i] = (uint8_t) (i + 1u);
   }

   /* Unaligned start, still inside MEM1. */
   WII_CHECK(wii_mem_write_bytes(&setup.memory, WII_MEM1_BASE + 5u, in, sizeof(in)));
   memset(out, 0, sizeof(out));
   WII_CHECK(wii_mem_read_bytes(&setup.memory, WII_MEM1_BASE + 5u, out, sizeof(out)));
   WII_CHECK(memcmp(in, out, sizeof(in)) == 0);

   WII_CHECK(wii_mem_zero(&setup.memory, WII_MEM1_BASE + 5u, sizeof(in)));
   WII_CHECK(wii_mem_read_bytes(&setup.memory, WII_MEM1_BASE + 5u, out, sizeof(out)));
   for (unsigned i = 0; i < sizeof(out); i++) {
      WII_CHECK_U32(out[i], 0u);
   }

   /* A span that runs off the end of MEM1 is refused as a whole. */
   WII_CHECK(!wii_mem_write_bytes(&setup.memory, WII_MEM1_BASE + 0x100000u - 4u,
                                  in, sizeof(in)));
   WII_CHECK(!wii_mem_read_bytes(&setup.memory, WII_MEM1_BASE + 0x100000u - 4u,
                                 out, sizeof(out)));

   test_memory_teardown(&setup);
}
