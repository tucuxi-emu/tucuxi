/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdlib.h>

#include "wii/boot.h"

WII_TEST(boot_info_defaults)
{
   uint8_t *mem1 = calloc(1, 0x100000);
   uint8_t *mem2 = calloc(1, 0x100000);
   wii_memory memory;
   WII_CHECK(mem1 != NULL && mem2 != NULL);
   WII_CHECK(wii_memory_init(&memory, mem1, 0x100000, mem2, 0x100000));

   WII_CHECK(wii_init_boot_info(&memory, "RSPE"));

   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&memory, 0x80000000u, 4, &value));
   WII_CHECK_U32(value, 0x52535045u);
   WII_CHECK(wii_mem_read(&memory, 0x80000018u, 4, &value));
   WII_CHECK_U32(value, 0x5D1C9EA3u);
   WII_CHECK(wii_mem_read(&memory, 0x80000020u, 4, &value));
   WII_CHECK_U32(value, 0x0D15EA5Eu);
   WII_CHECK(wii_mem_read(&memory, 0x80000028u, 4, &value));
   WII_CHECK_U32(value, WII_MEM1_SIZE);
   WII_CHECK(wii_mem_read(&memory, 0x800000FCu, 4, &value));
   WII_CHECK_U32(value, 0x2B73A840u);
   WII_CHECK(wii_mem_read(&memory, 0x80003100u, 4, &value));
   WII_CHECK_U32(value, WII_MEM1_SIZE);
   WII_CHECK(wii_mem_read(&memory, 0x80003118u, 4, &value));
   WII_CHECK_U32(value, WII_MEM2_SIZE);

   free(mem1);
   free(mem2);
}

WII_TEST(boot_info_rejects_truncated_memory)
{
   uint8_t mem1[16] = { 0 };
   uint8_t mem2[16] = { 0 };
   wii_memory memory;
   WII_CHECK(wii_memory_init(&memory, mem1, sizeof(mem1), mem2, sizeof(mem2)));

   WII_CHECK(!wii_init_boot_info(&memory, "TEST"));
}
