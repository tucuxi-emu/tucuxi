/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Minimal libogc probe: open /dev/es, read the title id, store the result at
 * 0x80001000 and loop. No console, video or filesystem dependencies.
 */

#include <gccore.h>
#include <ogc/es.h>
#include <ogc/ios.h>

int
main(void)
{
   s32 fd = IOS_Open("/dev/es", 0);
   u64 title_id = 0;
   s32 result = ES_GetTitleID(&title_id);

   volatile u32 *out = (volatile u32 *) 0x80001000;
   out[0] = (u32) fd;
   out[1] = (u32) result;
   out[2] = (u32) (title_id >> 32);
   out[3] = (u32) title_id;

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");

   for (;;) {
   }
   return 0;
}
