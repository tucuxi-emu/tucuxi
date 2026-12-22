/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/audio_stretch.h"

#include <string.h>

#define BLOCK WII_AUDIO_STRETCH_BLOCK
#define FADE 240u   /* samples of the fade after a jump: 5 ms at 48 kHz */
#define DRIFT 480.0f /* jump once this far from the wanted place */
#define SEARCH 240  /* look this far to both sides for the best match */
#define COARSE 4    /* first look at every fourth place and sample */
#define HISTORY 2048u /* played samples kept to jump back to */
/* Samples over which the guest's speed is averaged: about a third of a second. */
#define MEMORY 16384.0f
/* Within this of full speed the ring's own correction is enough. */
#define DEAD_ZONE 0.05f
#define FILL_WEIGHT 0.5f

void
wii_audio_stretch_init(wii_audio_stretch *stretch)
{
   memset(stretch, 0, sizeof(*stretch));
   stretch->factor = 1.0f;
   /* A first guess of full speed, since the first blocks alone say little. */
   stretch->made = stretch->used = MEMORY * 0.25f;
}

void
wii_audio_stretch_put(wii_audio_stretch *stretch, const uint8_t *samples, uint32_t count)
{
   if (stretch->next > HISTORY && stretch->count + count > WII_AUDIO_STRETCH_HELD) {
      const uint32_t drop = stretch->next - HISTORY;
      const uint32_t keep = stretch->count - drop;
      memmove(stretch->left, stretch->left + drop, keep * sizeof(int16_t));
      memmove(stretch->right, stretch->right + drop, keep * sizeof(int16_t));
      stretch->count = keep;
      stretch->next -= drop;
      stretch->wanted -= (float) drop;
   }
   for (uint32_t i = 0; i < count && stretch->count < WII_AUDIO_STRETCH_HELD; i++, samples += 4) {
      stretch->right[stretch->count] = (int16_t) (samples[0] << 8 | samples[1]);
      stretch->left[stretch->count] = (int16_t) (samples[2] << 8 | samples[3]);
      stretch->count++;
   }
}

/* How much the fade's length of sound at `at` looks like that at `next`. */
static float
likeness(const wii_audio_stretch *stretch, uint32_t at, uint32_t step)
{
   const int16_t *left = stretch->left;
   const int16_t *right = stretch->right;
   float product = 0.0f;
   float energy = 1.0f;
   for (uint32_t i = 0; i < FADE; i += step) {
      const float a = (float) (left[stretch->next + i] + right[stretch->next + i]);
      const float b = (float) (left[at + i] + right[at + i]);
      product += a * b;
      energy += b * b;
   }
   /* The square of the normalised correlation, with its sign: no root. */
   return (product < 0.0f ? -product : product) * product / energy;
}

/* The best place within SEARCH of `centre`; all of it is held. */
static uint32_t
best_match(const wii_audio_stretch *stretch, uint32_t centre)
{
   uint32_t best = centre;
   float score = likeness(stretch, centre, COARSE);
   for (int offset = -SEARCH; offset <= SEARCH; offset += COARSE) {
      const uint32_t at = (uint32_t) ((int) centre + offset);
      const float s = likeness(stretch, at, COARSE);
      if (s > score) {
         score = s;
         best = at;
      }
   }
   const uint32_t coarse = best;
   score = likeness(stretch, best, 1);
   for (int offset = 1 - COARSE; offset < COARSE; offset++) {
      const uint32_t at = (uint32_t) ((int) coarse + offset);
      const float s = likeness(stretch, at, 1);
      if (s > score) {
         score = s;
         best = at;
      }
   }
   return best;
}

static void
fade(int16_t *out, const int16_t *from, const int16_t *to)
{
   for (int i = 0; i < (int) FADE; i++) {
      out[i] = (int16_t) ((from[i] * ((int) FADE - i) + to[i] * i) / (int) FADE);
   }
}

bool
wii_audio_stretch_get(wii_audio_stretch *stretch, int16_t *left, int16_t *right)
{
   const uint32_t next = stretch->next;
   if (next + BLOCK > stretch->count) {
      return false;
   }

   uint32_t from = next;
   const float drift = (float) next - stretch->wanted;
   if (drift >= DRIFT || drift <= -DRIFT) {
      const uint32_t reach = (uint32_t) (SEARCH + COARSE);
      const uint32_t centre = stretch->wanted > 0.0f ? (uint32_t) stretch->wanted : 0u;
      if (centre + reach + BLOCK > stretch->count) {
         return false; /* a jump forward needs to see further */
      }
      if (centre >= reach) {
         from = best_match(stretch, centre);
         stretch->jumps++;
      }
   }
   memcpy(left, &stretch->left[from], BLOCK * sizeof(int16_t));
   memcpy(right, &stretch->right[from], BLOCK * sizeof(int16_t));
   if (from != next) {
      fade(left, &stretch->left[next], &stretch->left[from]);
      fade(right, &stretch->right[next], &stretch->right[from]);
   }
   stretch->next = from + BLOCK;
   if (stretch->factor == 1.0f) {
      stretch->wanted = (float) stretch->next; /* nothing left to catch up */
   } else {
      stretch->wanted += (float) BLOCK / stretch->factor;
   }
   return true;
}

void
wii_audio_stretch_follow(wii_audio_stretch *stretch, const wii_audio_ring *ring, uint32_t made)
{
   const uint32_t played = __atomic_load_n(&ring->played, __ATOMIC_ACQUIRE);
   const uint32_t used = played - stretch->last_played;
   stretch->last_played = played;
   if (used == 0u && !__atomic_load_n(&ring->playing, __ATOMIC_RELAXED)) {
      return; /* filling: says nothing about the guest's speed */
   }

   stretch->made += (float) made;
   stretch->used += (float) used;
   if (stretch->made > MEMORY) {
      const float scale = MEMORY / stretch->made;
      stretch->made *= scale;
      stretch->used *= scale;
   }
   const float speed = stretch->used / stretch->made;
   const float target = (float) WII_AUDIO_RING_TARGET;
   const float fill = (float) (ring->written - played);
   float factor = speed + (target - fill) / target * FILL_WEIGHT;
   if (speed > 1.0f - DEAD_ZONE && speed < 1.0f + DEAD_ZONE && fill > target * 0.5f &&
       fill < target * 1.75f) {
      factor = 1.0f;
   }
   factor = factor > WII_AUDIO_STRETCH_MAX ? WII_AUDIO_STRETCH_MAX : factor;
   stretch->factor = factor < WII_AUDIO_STRETCH_MIN ? WII_AUDIO_STRETCH_MIN : factor;
}
