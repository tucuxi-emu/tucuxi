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

/* IOS writes its version (number << 16 | revision) to both words when it
 * starts; the SDK compares them and shows ERROR #002 when they differ. */
WII_TEST(boot_info_reports_one_running_ios_in_both_words)
{
   uint8_t *mem1 = calloc(1, 0x100000);
   uint8_t *mem2 = calloc(1, 0x100000);
   wii_memory memory;
   WII_CHECK(mem1 != NULL && mem2 != NULL);
   WII_CHECK(wii_memory_init(&memory, mem1, 0x100000, mem2, 0x100000));
   WII_CHECK(wii_init_boot_info(&memory, "TEST"));

   uint32_t running = 0;
   uint32_t expected = 0;
   WII_CHECK(wii_mem_read(&memory, 0x80003140u, 4, &running));
   WII_CHECK(wii_mem_read(&memory, 0x80003188u, 4, &expected));
   WII_CHECK_U32(expected, running);

   WII_CHECK(wii_boot_set_ios(&memory, 55u, 0x161Eu));
   WII_CHECK(wii_mem_read(&memory, 0x80003140u, 4, &running));
   WII_CHECK(wii_mem_read(&memory, 0x80003188u, 4, &expected));
   WII_CHECK_U32(running, 0x0037161Eu);
   WII_CHECK_U32(expected, 0x0037161Eu);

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

/* A direct DOL load has no apploader, so the loader itself must move the arena
 * past the image: libogc2 takes its heap from arena-low and would otherwise
 * hand out memory inside the image and clear its own text. */
WII_TEST(boot_info_arena_starts_above_the_image)
{
   uint8_t *mem1 = calloc(1, 0x100000);
   uint8_t *mem2 = calloc(1, 0x100000);
   wii_memory memory;
   WII_CHECK(mem1 != NULL && mem2 != NULL);
   WII_CHECK(wii_memory_init(&memory, mem1, 0x100000, mem2, 0x100000));
   WII_CHECK(wii_init_boot_info(&memory, "TEST"));

   wii_image_info info = { 0 };
   info.text_min = 0x80003F00u;
   info.text_max = 0x80090384u;
   info.data_min = 0x800903A0u;
   info.data_max = 0x801C07D4u;
   info.bss_address = 0x801C07D4u;
   info.bss_size = 0xC5184u;
   WII_CHECK(wii_boot_set_arena_above_image(&memory, &info));

   uint32_t low = 0;
   uint32_t high = 0;
   uint32_t low_libogc = 0;
   uint32_t high_libogc = 0;
   WII_CHECK(wii_mem_read(&memory, 0x80000030u, 4, &low));
   WII_CHECK(wii_mem_read(&memory, 0x80000034u, 4, &high));
   WII_CHECK(wii_mem_read(&memory, 0x8000310Cu, 4, &low_libogc));
   WII_CHECK(wii_mem_read(&memory, 0x80003110u, 4, &high_libogc));
   /* The image and BSS end at 0x80285958, aligned up to 32 bytes. */
   WII_CHECK_U32(low, 0x80285960u);
   WII_CHECK_U32(low_libogc, 0x80285960u);
   WII_CHECK_U32(high, 0x817FEC60u);
   WII_CHECK_U32(high_libogc, 0x817FEC60u);

   /* Data without BSS still moves the bound past the data. */
   info.bss_address = 0;
   info.bss_size = 0;
   WII_CHECK(wii_boot_set_arena_above_image(&memory, &info));
   WII_CHECK(wii_mem_read(&memory, 0x80000030u, 4, &low));
   WII_CHECK_U32(low, 0x801C07E0u);

   WII_CHECK(!wii_boot_set_arena_above_image(&memory, NULL));

   free(mem1);
   free(mem2);
}
