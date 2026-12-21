/* SPDX-License-Identifier: GPL-2.0-or-later */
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

/* A boot program that starts in real mode (translation off, as a channel's
 * NAND loader does) names a physical entry; its sections are still linked at
 * cached addresses. The low physical aliases are guest RAM. */
WII_TEST(dol_accepts_a_physical_entry_point)
{
   uint8_t dol[DOL_SIZE];
   const size_t size = make_test_dol(dol);
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_image_info info;
   char error[128] = { 0 };

   setup_image(&memory, &mem1, &mem2);

   write_be32(dol, 0xE0, 0x00003100u);
   WII_CHECK(wii_load_dol(&memory, dol, size, &info, error, sizeof(error)));
   WII_CHECK_U32(info.entry, 0x00003100u);
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&memory, info.entry, 4, &value));
   WII_CHECK_U32(value, 0x3860002Au);

   write_be32(dol, 0xE0, 0x10000100u); /* MEM2, physical */
   WII_CHECK(wii_load_dol(&memory, dol, size, &info, error, sizeof(error)));

   write_be32(dol, 0xE0, 0x00200000u); /* past MEM1 (1 MiB here) */
   WII_CHECK(!wii_load_dol(&memory, dol, size, &info, error, sizeof(error)));

   free(mem1);
   free(mem2);
}

/* A BSS range that overlaps a loaded section must not erase it: the section
 * wins. Channel NAND loaders ship such headers (BSS inside their data). */
WII_TEST(dol_bss_does_not_erase_overlapping_sections)
{
   uint8_t dol[DOL_SIZE];
   const size_t size = make_test_dol(dol);
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_image_info info;
   char error[128] = { 0 };

   setup_image(&memory, &mem1, &mem2);
   WII_CHECK(wii_mem_write_bytes(&memory, 0x80003208, "\xFF\xFF\xFF\xFF", 4));

   /* BSS 0x80003100..0x80003210 covers text, data and 8 bytes past them. */
   write_be32(dol, 0xD8, 0x80003100u);
   write_be32(dol, 0xDC, 0x110u);
   WII_CHECK(wii_load_dol(&memory, dol, size, &info, error, sizeof(error)));

   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&memory, 0x80003100, 4, &value));
   WII_CHECK_U32(value, 0x3860002Au);
   WII_CHECK(wii_mem_read(&memory, 0x80003200, 4, &value));
   WII_CHECK_U32(value, 0xDEADBEEFu);
   WII_CHECK(wii_mem_read(&memory, 0x80003208, 4, &value));
   WII_CHECK_U32(value, 0u);

   free(mem1);
   free(mem2);
}

WII_TEST(dol_invalid_later_section_does_not_modify_ram)
{
   uint8_t dol[DOL_SIZE];
   const size_t size = make_test_dol(dol);
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_image_info info;
   char error[128];

   setup_image(&memory, &mem1, &mem2);
   WII_CHECK(wii_mem_write(&memory, 0x80003100u, 4, 0xCAFEBABEu));
   write_be32(dol, 0x64, 0x70000000u); /* data[0] follows valid text[0] */

   WII_CHECK(!wii_load_dol(&memory, dol, size, &info, error, sizeof(error)));
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&memory, 0x80003100u, 4, &value));
   WII_CHECK_U32(value, 0xCAFEBABEu);

   free(mem1);
   free(mem2);
}

WII_TEST(elf_invalid_later_segment_does_not_modify_ram)
{
   uint8_t elf[0x78];
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_image_info info;
   char error[128];

   memset(elf, 0, sizeof(elf));
   memcpy(elf, "\x7f" "ELF", 4);
   elf[4] = 1; /* ELF32 */
   elf[5] = 2; /* Big-endian */
   wii_store_be16(elf + 0x10, 2);  /* ET_EXEC */
   wii_store_be16(elf + 0x12, 20); /* PowerPC */
   write_be32(elf, 0x18, 0x80003100u);
   write_be32(elf, 0x1C, 0x34);
   wii_store_be16(elf + 0x2A, 0x20);
   wii_store_be16(elf + 0x2C, 2);

   for (unsigned i = 0; i < 2; i++) {
      const size_t header = 0x34 + i * 0x20;
      write_be32(elf, header + 0x00, 1); /* PT_LOAD */
      write_be32(elf, header + 0x04, 0x74);
      write_be32(elf, header + 0x08, 0x80003100u + i * 4u);
      write_be32(elf, header + 0x0C, 0x80003100u + i * 4u);
      write_be32(elf, header + 0x10, 4);
      write_be32(elf, header + 0x14, 4);
   }
   write_be32(elf, 0x74, 0xDEADBEEFu);
   /* Second segment is outside RAM but otherwise matches the first. */
   write_be32(elf, 0x54 + 0x08, 0x70000000u);
   write_be32(elf, 0x54 + 0x0C, 0x70000000u);

   setup_image(&memory, &mem1, &mem2);
   WII_CHECK(wii_mem_write(&memory, 0x80003100u, 4, 0xCAFEBABEu));
   WII_CHECK(!wii_load_elf(&memory, elf, sizeof(elf), &info, error, sizeof(error)));

   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&memory, 0x80003100u, 4, &value));
   WII_CHECK_U32(value, 0xCAFEBABEu);

   free(mem1);
   free(mem2);
}

/* libogc's crt0 starts with a branch over "_arg" and an empty argv record;
 * a loader that passes arguments fills the record in (the Homebrew
 * Channel's convention). */
WII_TEST(image_argv_fills_libogc_record)
{
   uint8_t dol[0x130] = { 0 };
   (void) make_test_dol(dol);
   const size_t size = sizeof(dol);
   write_be32(dol, 0x90, 0x30);    /* text[0] now 0x30 bytes */
   write_be32(dol, 0x1C, 0);       /* no data section */
   write_be32(dol, 0x64, 0);
   write_be32(dol, 0xAC, 0);
   write_be32(dol, 0x100, 0x48000024u); /* b +0x24 */
   write_be32(dol, 0x104, 0x5F617267u); /* "_arg" */
   for (unsigned i = 0; i < 6; i++) {
      write_be32(dol, 0x108 + i * 4u, 0x11111111u);
   }
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_image_info info;
   setup_image(&memory, &mem1, &mem2);
   WII_CHECK(wii_load_dol(&memory, dol, size, &info, NULL, 0));

   const char *const args[] = { "sd:/apps/x/boot.dol", "-v" };
   WII_CHECK(wii_image_set_argv(&memory, &info, args, 2));

   uint32_t words[6] = { 0 };
   for (unsigned i = 0; i < 6; i++) {
      WII_CHECK(wii_mem_read(&memory, 0x80003108u + i * 4u, 4, &words[i]));
   }
   WII_CHECK_U32(words[0], 0x5F617267u); /* argv magic */
   WII_CHECK_U32(words[2], 23u);         /* "sd:/apps/x/boot.dol\0-v\0" */
   WII_CHECK_U32(words[3], 0);           /* argc, argv and the end are */
   WII_CHECK_U32(words[4], 0);           /* built by libogc's build_argv */
   WII_CHECK_U32(words[5], 0);
   /* The command line lies past the BSS, which crt0 clears. */
   WII_CHECK(words[1] >= 0x80003310u && (words[1] & 3u) == 0);
   char line[23];
   WII_CHECK(wii_mem_read_bytes(&memory, words[1], line, sizeof(line)));
   WII_CHECK(memcmp(line, "sd:/apps/x/boot.dol\0-v\0", 23) == 0);
   free(mem1);
   free(mem2);
}

WII_TEST(image_argv_needs_the_arg_marker)
{
   uint8_t dol[DOL_SIZE];
   const size_t size = make_test_dol(dol);
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_image_info info;
   setup_image(&memory, &mem1, &mem2);
   WII_CHECK(wii_load_dol(&memory, dol, size, &info, NULL, 0));
   const char *const args[] = { "sd:/apps/x/boot.dol" };
   WII_CHECK(!wii_image_set_argv(&memory, &info, args, 1));
   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&memory, 0x80003108u, 4, &value));
   WII_CHECK_U32(value, 0); /* nothing written */
   free(mem1);
   free(mem2);
}
