/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Test module for the REL loader probe.
 *
 * Built as a freestanding PowerPC ELF at address 0, then packed into a REL
 * by tools/relbuild.py. The probe links it and calls _prolog(), which checks
 * that both data relocations and the call through a relocated function
 * pointer survived the link. A correct link returns EXPECTED_RESULT; any
 * failed check returns a small nonzero code instead.
 */

typedef unsigned int u32;

/* Expected return value, shared with the probe's source. */
#define REL_PROBE_RESULT 0x600D1003u

static u32
add(u32 a, u32 b)
{
   return a + b;
}

static const char s_text[] = "REL";
static volatile u32 s_marker = 0x00001000u;
static u32 (*volatile s_add)(u32, u32) = add;
static const char *volatile s_text_pointer = s_text;

u32
_prolog(void)
{
   if (s_add(2u, 3u) != 5u) {
      return 1u;
   }
   if (s_text_pointer[0] != 'R' || s_text_pointer[1] != 'E' ||
       s_text_pointer[2] != 'L' || s_text_pointer[3] != '\0') {
      return 2u;
   }
   return REL_PROBE_RESULT;
}
