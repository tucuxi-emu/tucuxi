/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include "wii/pace.h"

#define TICKS(us) ((uint64_t) (us) * 243u / 4u) /* 60.75 MHz */

WII_TEST(pace_sleeps_only_while_the_guest_is_ahead)
{
   wii_pace pace;
   wii_pace_start(&pace, TICKS(1000), 5000);
   WII_CHECK(wii_pace_ahead(&pace, TICKS(17000), 11000) == 10000);
   WII_CHECK(wii_pace_ahead(&pace, TICKS(17000), 21000) == 0);
   /* 100 ms late: 50 ms of that is given up, so it may sprint for 50. */
   WII_CHECK(wii_pace_ahead(&pace, TICKS(17000), 121000) == 0);
   WII_CHECK(wii_pace_ahead(&pace, TICKS(67000), 121000) == 0);
   WII_CHECK(wii_pace_ahead(&pace, TICKS(77000), 121000) == 10000);
}

/* A WiiWare title's loader sets the timebase to zero after the guest has
 * fallen behind and the anchor has moved. The host slept for ever. */
WII_TEST(pace_does_not_sleep_when_the_guest_sets_its_clock)
{
   wii_pace pace;
   wii_pace_start(&pace, 0, 0);
   WII_CHECK(wii_pace_ahead(&pace, TICKS(5000), 200000) == 0);
   WII_CHECK(wii_pace_ahead(&pace, TICKS(100), 201000) == 0);
   /* Pacing goes on from there. */
   WII_CHECK(wii_pace_ahead(&pace, TICKS(16100), 207000) == 10000);

   /* To a date years ahead, and back. */
   WII_CHECK(wii_pace_ahead(&pace, TICKS(800000000000000ull / 1000u), 220000) == 0);
   WII_CHECK(wii_pace_ahead(&pace, 0, 230000) == 0);
   WII_CHECK(wii_pace_ahead(&pace, TICKS(3000), 231000) == 2000);
}
