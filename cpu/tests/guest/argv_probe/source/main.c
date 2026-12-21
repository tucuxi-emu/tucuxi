/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * argv fixture: what main() receives when the loader passes a command line
 * the way the Homebrew Channel does (wii_image_set_argv, WII_ARGV).
 *
 * Run with WII_ARGV="sd:/apps/argv_probe/boot.dol --hello". Results at
 * 0x80001000:
 *   [0] argc (2 expected)
 *   [1] 1 if argv[0] is the program's path
 *   [2] 1 if argv[1] is "--hello"
 *   [3] 1 if the heap starts past the arguments (malloc does not hand out
 *       their memory)
 * r3 at the exit holds them as nibbles, 0x2111 when all pass, for runners
 * that only report registers (the launcher).
 */

#include <gccore.h>
#include <stdlib.h>
#include <string.h>

#define OUT ((volatile u32 *) 0x80001000)

int
main(int argc, char **argv)
{
   OUT[0] = (u32) argc;
   OUT[1] = argc > 0 && argv[0] && strcmp(argv[0], "sd:/apps/argv_probe/boot.dol") == 0;
   OUT[2] = argc > 1 && argv[1] && strcmp(argv[1], "--hello") == 0;
   OUT[3] = 0;
   if (argc > 0) {
      const char *last = argv[argc - 1];
      char *block = malloc(64);
      OUT[3] = block && (u32) block >= (u32) (last + strlen(last) + 1) &&
               (u32) block >= (u32) (argv + argc);
      free(block);
   }

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   register u32 summary __asm__("r3") =
      (OUT[0] << 12) | (OUT[1] << 8) | (OUT[2] << 4) | OUT[3];
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc"
                    :
                    : "r"(summary)
                    : "r0", "memory");

   for (;;) {
   }
   return 0;
}
