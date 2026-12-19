/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * REL loader fixture.
 *
 * Copies the embedded test module to a 32-byte aligned buffer, links it with
 * the guest-side REL linker and calls the module's _prolog. The module's
 * relocations point at a string and a function in its own .text; _prolog
 * checks both and returns REL_PROBE_RESULT when they survived the link.
 *
 * Results are stored at 0x80001000 for run_guest to dump:
 *   [0] rel_link() status, 0 when the link succeeded
 *   [1] _prolog()'s return value, REL_PROBE_RESULT on success
 *   [2] section table entries, including the dummy entry (4)
 *   [3] relocation records applied (9)
 */

#include <gccore.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "rel_link.h"

/* Provided by the generated source/module_rel.c. */
extern const unsigned char module_rel[];
extern const size_t module_rel_size;

#define REL_PROBE_RESULT 0x600D1003u
#define REL_PROBE_SECTIONS 4u
#define REL_PROBE_RELOCATIONS 9u

static volatile u32 *const s_out = (volatile u32 *) 0x80001000;
static u8 s_image[16 * 1024] __attribute__((aligned(32)));
static u8 s_bss[8 * 1024] __attribute__((aligned(32)));

int
main(void)
{
   for (unsigned i = 0; i < 4; i++) {
      s_out[i] = 0xEEEEEEEEu;
   }

   if (module_rel_size > sizeof(s_image)) {
      s_out[0] = REL_LINK_BAD_SECTION;
   } else {
      memcpy(s_image, module_rel, module_rel_size);
      rel_module module;
      s_out[0] = rel_link(&module, s_image, (u32) module_rel_size, s_bss,
                          sizeof(s_bss));
      if (s_out[0] == REL_LINK_OK) {
         if (module.prolog) {
            s_out[1] = ((u32 (*)(void)) (uintptr_t) module.prolog)();
         } else {
            s_out[1] = 0xDEADDEADu;
         }
         s_out[2] = module.section_count;
         s_out[3] = module.relocations;
      }
   }

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");

   for (;;) {
   }
   return 0;
}
