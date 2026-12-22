/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdlib.h>

#include "wii/boot.h"
#include "wii/cpu.h"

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
   /* libogc reads the card only into buffers below the end of MEM1. */
   WII_CHECK(wii_mem_read(&memory, 0x80003108u, 4, &value));
   WII_CHECK(value == 0x81800000u);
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

/* libogc's exit looks for the Homebrew Channel's stub, 'STUBHAXX' at
 * 0x80001804, and jumps to 0x80001800. Without it a program that exits
 * loops for ever. Ours ends the run, whatever system call handler the
 * program installed. */
WII_TEST(boot_return_stub_ends_the_run)
{
   uint8_t *mem1 = calloc(1, 0x4000);
   uint8_t *mem2 = calloc(1, 0x1000);
   wii_memory memory;
   WII_CHECK(mem1 != NULL && mem2 != NULL);
   WII_CHECK(wii_memory_init(&memory, mem1, 0x4000, mem2, 0x1000));
   WII_CHECK(wii_init_boot_info(&memory, NULL));

   uint32_t value = 0;
   WII_CHECK(wii_mem_read(&memory, 0x80001804u, 4, &value));
   WII_CHECK_U32(value, 0x53545542u); /* 'STUB' */
   WII_CHECK(wii_mem_read(&memory, 0x80001808u, 4, &value));
   WII_CHECK_U32(value, 0x48415858u); /* 'HAXX' */

   WII_CHECK(wii_mem_write(&memory, 0x80000C00u, 4, 0x4C000064u)); /* rfi */
   wii_cpu cpu;
   wii_cpu_init(&cpu, &memory, 0x80001800u);
   wii_cpu_set_guest_mode(&cpu, true);
   wii_cpu_set_sc_exit(&cpu);
   for (unsigned i = 0; i < 16 && cpu.halt == WII_HALT_NONE; i++) {
      (void) wii_cpu_step(&cpu);
   }
   WII_CHECK(cpu.halt == WII_HALT_SC);
   WII_CHECK_U32(cpu.gpr[0], WII_SC_EXIT_MARKER);

   free(mem1);
   free(mem2);
}
