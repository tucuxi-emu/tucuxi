/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file pace.h
 * @brief Keep the guest's clock from running ahead of real time.
 *
 * Idle skipping (wii_cpu_set_idle()) can move the guest's timebase a whole
 * field at once, so a guest with little to do would run its frames, timers
 * and input faster than the wall clock. The host asks here how long to sleep.
 *
 * Programs may also set the timebase (`mttb`): the Nintendo SDK and libogc
 * set it to zero when they start. Such a jump is not time that passed.
 *
 * @ingroup wii_cpu
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A guest further behind than this is not made to catch up. */
#define WII_PACE_MAX_BEHIND_US 50000
/** @brief A guest further ahead than this has set its clock. Above what idle
 *         skips can add between two calls. */
#define WII_PACE_MAX_AHEAD_US 500000

/** @brief A moment on both clocks. */
typedef struct wii_pace
{
   uint64_t tb;     /**< Guest timebase (60.75 MHz). */
   int64_t wall_us; /**< Real time, in microseconds from any start. */
} wii_pace;

/** @brief Start pacing from this moment. */
void
wii_pace_start(wii_pace *pace, uint64_t tb, int64_t wall_us);

/**
 * @brief How long to sleep now, in microseconds; 0 if the guest is not ahead.
 *
 * Moves the anchor when the guest is too far behind, or has set its clock.
 */
int64_t
wii_pace_ahead(wii_pace *pace, uint64_t tb, int64_t wall_us);

#ifdef __cplusplus
}
#endif
