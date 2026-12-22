/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/audio_ring.h"

#include <string.h>

#define MASK (WII_AUDIO_RING_SIZE - 1u)
/* Weight of one 3 ms callback in the smoothed fill: about 0.8 s. */
#define SMOOTHING (1.0f / 256.0f)
#define MAX_CORRECTION 0.005f

void
wii_audio_ring_init(wii_audio_ring *ring, int16_t *left, int16_t *right)
{
   memset(ring, 0, sizeof(*ring));
   ring->left = left;
   ring->right = right;
   ring->rate = 48000u;
   ring->fill = (float) WII_AUDIO_RING_TARGET;
}

uint32_t
wii_audio_ring_write(wii_audio_ring *ring, const uint8_t *samples, uint32_t count, uint32_t rate)
{
   const uint32_t written = ring->written; /* only this thread changes it */
   const uint32_t used = written - __atomic_load_n(&ring->played, __ATOMIC_ACQUIRE);
   const uint32_t room = WII_AUDIO_RING_SIZE - used;

   if (count > room) {
      ring->dropped += count - room;
      count = room;
   }
   for (uint32_t i = 0; i < count; i++, samples += 4) {
      const uint32_t at = (written + i) & MASK;
      ring->right[at] = (int16_t) (samples[0] << 8 | samples[1]);
      ring->left[at] = (int16_t) (samples[2] << 8 | samples[3]);
   }
   __atomic_store_n(&ring->rate, rate, __ATOMIC_RELAXED);
   return count;
}

void
wii_audio_ring_commit(wii_audio_ring *ring, uint32_t count)
{
   __atomic_store_n(&ring->written, ring->written + count, __ATOMIC_RELEASE);
}

wii_audio_ring_action
wii_audio_ring_frame(wii_audio_ring *ring, uint32_t offset)
{
   const uint32_t written = __atomic_load_n(&ring->written, __ATOMIC_ACQUIRE);
   uint32_t played = ring->played; /* only this thread changes it */

   if (!ring->playing) {
      if (written - played < WII_AUDIO_RING_TARGET) {
         return WII_AUDIO_RING_KEEP;
      }
      ring->playing = true;
      ring->starts++;
      ring->fill = (float) WII_AUDIO_RING_TARGET;
      return WII_AUDIO_RING_START;
   }

   uint32_t step = (offset - played) & MASK;
   bool late = false;
   if (step >= written - played) {
      /* The voice ran past the last sample, for example because callbacks
       * did not come for a while. */
      step = written - played;
      late = true;
   }
   played += step;
   __atomic_store_n(&ring->played, played, __ATOMIC_RELEASE);
   const uint32_t fill = written - played;
   ring->fill += ((float) fill - ring->fill) * SMOOTHING;
   if (late || fill < WII_AUDIO_RING_LOW) {
      ring->playing = false;
      return WII_AUDIO_RING_STOP;
   }
   return WII_AUDIO_RING_KEEP;
}

uint32_t
wii_audio_ring_position(const wii_audio_ring *ring)
{
   return ring->played & MASK;
}

float
wii_audio_ring_speed(const wii_audio_ring *ring)
{
   const float target = (float) WII_AUDIO_RING_TARGET;
   float error = (ring->fill - target) / target;
   error = error > 1.0f ? 1.0f : error < -1.0f ? -1.0f : error;
   return (float) __atomic_load_n(&ring->rate, __ATOMIC_RELAXED) * (1.0f + error * MAX_CORRECTION);
}
