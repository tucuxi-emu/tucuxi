/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/pace.h"

void
wii_pace_start(wii_pace *pace, uint64_t tb, int64_t wall_us)
{
   pace->tb = tb;
   pace->wall_us = wall_us;
}

int64_t
wii_pace_ahead(wii_pace *pace, uint64_t tb, int64_t wall_us)
{
   /* The 60.75 MHz timebase: us = ticks / 60.75 = ticks * 4 / 243. */
   const uint64_t guest_us = (tb - pace->tb) / 243u * 4u + (tb - pace->tb) % 243u * 4u / 243u;
   if (tb < pace->tb ||
       guest_us > (uint64_t) (wall_us - pace->wall_us) + WII_PACE_MAX_AHEAD_US) {
      wii_pace_start(pace, tb, wall_us); /* the guest set its clock */
      return 0;
   }
   const int64_t ahead_us = (int64_t) guest_us - (wall_us - pace->wall_us);
   if (ahead_us < -WII_PACE_MAX_BEHIND_US) {
      wii_pace_start(pace, tb, wall_us - WII_PACE_MAX_BEHIND_US);
   }
   return ahead_us > 0 ? ahead_us : 0;
}
