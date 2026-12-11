#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "wii/dol.h"

#define DOL_SIZE 0x110

static void
write_be32(uint8_t *buffer, size_t offset, uint32_t value)
{
   wii_store_be32(buffer + offset, value);
}

static size_t
make_test_dol(uint8_t *buffer)
{
   memset(buffer, 0, DOL_SIZE);

   /* text[0]: 8 bytes at 0x80003100 */
   write_be32(buffer, 0x00, 0x100);
   write_be32(buffer, 0x48, 0x80003100);
   write_be32(buffer, 0x90, 8);

   /* data[0]: 4 bytes at 0x80003200 */
   write_be32(buffer, 0x1C, 0x100 + 8);
   write_be32(buffer, 0x64, 0x80003200);
   write_be32(buffer, 0xAC, 4);

   write_be32(buffer, 0xD8, 0x80003300);
   write_be32(buffer, 0xDC, 16);
   write_be32(buffer, 0xE0, 0x80003100);

   /* 0x3860002A = addi r3, r0, 42; 0x44000002 = sc */
   write_be32(buffer, 0x100, 0x3860002Au);
   write_be32(buffer, 0x104, 0x44000002u);
   write_be32(buffer, 0x108, 0xDEADBEEFu);

   return DOL_SIZE;
}

static void
setup_image(wii_memory *memory, uint8_t **mem1, uint8_t **mem2)
{
   *mem1 = calloc(1, 0x100000);
   *mem2 = calloc(1, 0x100000);
   WII_CHECK(*mem1 != NULL);
   WII_CHECK(*mem2 != NULL);
   WII_CHECK(wii_memory_init(memory, *mem1, 0x100000, *mem2, 0x100000));
}

WII_TEST(dol_loads_sections_and_bss)
{
   uint8_t dol[DOL_SIZE];
   const size_t size = make_test_dol(dol);
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_image_info info;
   char error[128] = { 0 };

   setup_image(&memory, &mem1, &mem2);

   /* Pre-fill BSS so zeroing is observable. */
   WII_CHECK(wii_mem_write_bytes(&memory, 0x80003300, "\xFF\xFF\xFF\xFF", 4));

   WII_CHECK(wii_load_dol(&memory, dol, size, &info, error, sizeof(error)));
   WII_CHECK_U32(info.entry, 0x80003100u);
   WII_CHECK_U32(info.bss_address, 0x80003300u);
   WII_CHECK_U32(info.bss_size, 16u);

   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&memory, 0x80003100, 4, &value));
   WII_CHECK_U32(value, 0x3860002Au);
   WII_CHECK(wii_mem_read(&memory, 0x80003104, 4, &value));
   WII_CHECK_U32(value, 0x44000002u);
   WII_CHECK(wii_mem_read(&memory, 0x80003200, 4, &value));
   WII_CHECK_U32(value, 0xDEADBEEFu);
   WII_CHECK(wii_mem_read(&memory, 0x80003300, 4, &value));
   WII_CHECK_U32(value, 0u);

   free(mem1);
   free(mem2);
}

WII_TEST(dol_rejects_bad_input)
{
   uint8_t dol[DOL_SIZE];
   const size_t size = make_test_dol(dol);
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_image_info info;
   char error[128];

   setup_image(&memory, &mem1, &mem2);

   WII_CHECK(!wii_load_dol(&memory, dol, 0x40, &info, error, sizeof(error)));

   uint8_t bad[DOL_SIZE];
   memcpy(bad, dol, size);
   write_be32(bad, 0x48, 0x70000000u); /* text address outside RAM */
   WII_CHECK(!wii_load_dol(&memory, bad, size, &info, error, sizeof(error)));

   memcpy(bad, dol, size);
   write_be32(bad, 0xE0, 0x1234567u); /* unaligned entry */
   WII_CHECK(!wii_load_dol(&memory, bad, size, &info, error, sizeof(error)));

   free(mem1);
   free(mem2);
}
