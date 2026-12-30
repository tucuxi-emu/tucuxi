/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <string.h>

#include "wii/cpu.h"
#include "wii/profile.h"
#include "wii/recomp_mem.h"

static wii_profile s_profile;

static void
add(uint32_t phase, uint32_t detail, unsigned count)
{
   for (unsigned i = 0; i < count; i++) {
      wii_profile_add(&s_profile, phase, detail);
   }
}

WII_TEST(profile_reports_shares_and_groups_operations)
{
   char text[2048];

   wii_profile_init(&s_profile);
   add(WII_PROFILE_NATIVE, 0x80003100u, 40);
   add(WII_PROFILE_NATIVE, 0x80004000u, 10);
   add(WII_PROFILE_HELPER, 0x10611072u, 10); /* ps_mul f3, f1, f1 */
   add(WII_PROFILE_HELPER, 0x10831072u, 20); /* ps_mul f4, f3, f1 */
   add(WII_PROFILE_MEMORY, 0xCC008000u, 15);
   add(WII_PROFILE_DISPATCH, 0x12345678u, 4);
   add(99u, 0, 1);
   wii_profile_end_window(&s_profile, 20000000u, 30375000u, 1000000u, 25u, 70000u, 250000u, 20u);

   const size_t used = wii_profile_report(&s_profile, 8, text, sizeof(text));
   WII_CHECK(used == strlen(text));
   WII_CHECK(strstr(text, "profile samples=100 dropped=0\n") != NULL);
   WII_CHECK(strstr(text, "profile_total other=1.0% native=50.0% helper=30.0% "
                          "memory=15.0% dispatch=4.0%\n") != NULL);
   WII_CHECK(strstr(text, "profile_helper ps_mul=30.00%\n") != NULL);
   WII_CHECK(strstr(text, "profile_memory CC008000=15.00%\n") != NULL);
   WII_CHECK(strstr(text, "profile_native 80003100=40.00% 80004000=10.00%\n") != NULL);
   WII_CHECK(strstr(text, "window at_s=0 ms=1000 pictures=25 vertices=70000 speed=50% mips=20.0 gpu_ms=12.5 other=1.0%") != NULL);
}

WII_TEST(profile_keeps_equal_counts_apart_and_windows_in_order)
{
   char text[1024];

   wii_profile_init(&s_profile);
   add(WII_PROFILE_NATIVE, 0x80003100u, 5);
   add(WII_PROFILE_NATIVE, 0x80003200u, 5);
   wii_profile_end_window(&s_profile, 0, 0, 10000000u, 0, 0, 0, 0);
   add(WII_PROFILE_WAIT, 0, 10);
   wii_profile_end_window(&s_profile, 0, 0, 10000000u, 0, 0, 0, 0);
   (void) wii_profile_report(&s_profile, 8, text, sizeof(text));
   WII_CHECK(strstr(text, "80003100=25.00%") != NULL);
   WII_CHECK(strstr(text, "80003200=25.00%") != NULL);
   WII_CHECK(strstr(text, "window at_s=0 ms=10000 pictures=0 vertices=0 speed=0% mips=0.0 native=100.0%\n") != NULL);
   WII_CHECK(strstr(text, "window at_s=10 ms=10000 pictures=0 vertices=0 speed=0% mips=0.0 wait=100.0%\n") != NULL);
}

WII_TEST(profile_survives_many_details_and_a_small_buffer)
{
   char text[64];

   wii_profile_init(&s_profile);
   for (uint32_t i = 0; i < 40000u; i++) {
      wii_profile_add(&s_profile, WII_PROFILE_NATIVE, 0x80000000u + i * 4u);
   }
   WII_CHECK_U32(s_profile.samples[WII_PROFILE_NATIVE], 40000u);
   WII_CHECK(s_profile.dropped >= 40000u - WII_PROFILE_SLOTS);
   for (unsigned i = 0; i < WII_PROFILE_WINDOWS + 5u; i++) {
      wii_profile_end_window(&s_profile, 0, 0, 1, 0, 0, 0, 0);
   }
   WII_CHECK_U32(s_profile.window_count, WII_PROFILE_WINDOWS);
   const size_t used = wii_profile_report(&s_profile, 8, text, sizeof(text));
   WII_CHECK(used == sizeof(text) - 1u && text[used] == '\0');
   wii_profile_init(&s_profile);
   (void) wii_profile_report(&s_profile, 8, text, sizeof(text));
   WII_CHECK(strcmp(text, "profile samples=0 dropped=0\n") == 0);
}

/* A helper marks its instruction and gives the block its mark back. */
WII_TEST(profile_helpers_restore_the_blocks_mark)
{
   static uint8_t mem1[0x10000];
   static uint8_t mem2[0x10000];
   wii_memory memory;
   static wii_cpu cpu;

   WII_CHECK(wii_memory_init(&memory, mem1, sizeof(mem1), mem2, sizeof(mem2)));
   wii_cpu_init(&cpu, &memory, 0x80003100u);
   wii_profile_enter_detail(&cpu.mark, WII_PROFILE_NATIVE, 0x80003100u);
   WII_CHECK(wii_recomp_execute(&cpu, 0x80003104u, 0x7C6428AEu)); /* lbzx */
   WII_CHECK_U32(cpu.mark.phase, WII_PROFILE_NATIVE);
   WII_CHECK_U32(cpu.mark.detail, 0x80003100u);
   (void) wii_recomp_load(&cpu, 0xCC008000u, 4, false, 3);
   (void) wii_recomp_store(&cpu, 0xCC008000u, 4, 3);
   WII_CHECK_U32(cpu.mark.phase, WII_PROFILE_NATIVE);
   WII_CHECK_U32(cpu.mark.detail, 0x80003100u);
}
