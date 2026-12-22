/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <math.h>
#include <stdlib.h>

#include "wii/audio_stretch.h"

#define PI 3.14159265358979
#define CHUNK 256u

static wii_audio_stretch s_stretch;
static int16_t s_out[2][480000];

/* A 440 Hz tone on the left, half as loud and inverted on the right. */
static int16_t
tone(uint32_t i)
{
   return (int16_t) lrint(12000.0 * sin(2.0 * PI * 440.0 * i / 48000.0));
}

static void
put_tone(uint32_t first, uint32_t count)
{
   uint8_t bytes[WII_AUDIO_STRETCH_INPUT * 4u];
   for (uint32_t i = 0; i < count; i++) {
      const uint16_t left = (uint16_t) tone(first + i);
      const uint16_t right = (uint16_t) (tone(first + i) / -2);
      bytes[i * 4u] = (uint8_t) (right >> 8);
      bytes[i * 4u + 1u] = (uint8_t) right;
      bytes[i * 4u + 2u] = (uint8_t) (left >> 8);
      bytes[i * 4u + 3u] = (uint8_t) left;
   }
   wii_audio_stretch_put(&s_stretch, bytes, count);
}

static uint32_t
run_tone(uint32_t input, float factor)
{
   uint32_t made = 0;
   wii_audio_stretch_init(&s_stretch);
   s_stretch.factor = factor;
   for (uint32_t i = 0; i < input; i += CHUNK) {
      put_tone(i, CHUNK);
      while (wii_audio_stretch_get(&s_stretch, &s_out[0][made], &s_out[1][made])) {
         made += WII_AUDIO_STRETCH_BLOCK;
      }
   }
   return made;
}

WII_TEST(audio_stretch_passes_full_speed_unchanged)
{
   const uint32_t made = run_tone(48000u, 1.0f);
   bool same = made >= 47000u;
   for (uint32_t i = 0; i < made; i++) {
      same = same && s_out[0][i] == tone(i) && s_out[1][i] == tone(i) / -2;
   }
   WII_CHECK(same);
   WII_CHECK(s_stretch.jumps == 0u);
}

/* Longer or shorter, but the same tone, without clicks. */
static void
check_tone(float factor)
{
   const uint32_t made = run_tone(96000u, factor);
   WII_CHECK(fabs((double) made / 96000.0 - factor) < factor * 0.03);
   uint32_t rising = 0;
   int step = 0;
   for (uint32_t i = 1; i < made; i++) {
      rising += s_out[0][i - 1u] < 0 && s_out[0][i] >= 0;
      const int d = abs(s_out[0][i] - s_out[0][i - 1u]);
      step = d > step ? d : step;
   }
   WII_CHECK(fabs(rising * 48000.0 / made - 440.0) < 5.0);
   WII_CHECK(step < 760); /* the tone itself moves by at most 691 */
   WII_CHECK(s_stretch.jumps > 10u);
}

WII_TEST(audio_stretch_keeps_the_pitch)
{
   check_tone(1.8f);
   check_tone(3.0f);
   check_tone(0.8f);
}

/* A minute of a guest at `speed`, making `block` samples at a time in bursts
 * of a frame, against callbacks of 3 ms. Returns how often the sound began. */
static uint32_t
play_guest(double speed, uint32_t block)
{
   static int16_t left[WII_AUDIO_RING_SIZE];
   static int16_t right[WII_AUDIO_RING_SIZE];
   wii_audio_ring ring;
   wii_audio_ring_init(&ring, left, right);
   wii_audio_stretch_init(&s_stretch);
   double voice = 0.0;
   uint32_t sent = 0;
   uint32_t frames = 0;
   for (uint32_t tick = 0; tick < 20000u; tick++) {
      while (frames * (1000.0 / 60.0) / speed <= tick * 3.0) {
         frames++;
         while (sent + block <= frames * 800u) {
            for (uint32_t i = 0; i < block; i += CHUNK) {
               const uint32_t count = block - i < CHUNK ? block - i : CHUNK;
               wii_audio_stretch_follow(&s_stretch, &ring, count);
               put_tone(sent + i, count);
               while (wii_audio_stretch_get(&s_stretch, s_out[0], s_out[1])) {
                  wii_audio_ring_commit(
                     &ring, wii_audio_ring_write(&ring, s_out[0], s_out[1],
                                                 WII_AUDIO_STRETCH_BLOCK, 48000u));
               }
            }
            sent += block;
         }
      }
      if (ring.playing) {
         voice += wii_audio_ring_speed(&ring) * 0.003;
      }
      if (wii_audio_ring_frame(&ring, (uint32_t) voice % WII_AUDIO_RING_SIZE) ==
          WII_AUDIO_RING_START) {
         voice = wii_audio_ring_position(&ring);
      }
   }
   WII_CHECK(ring.dropped == 0u);
   return ring.starts;
}

WII_TEST(audio_stretch_fills_the_gaps_of_a_slow_guest)
{
   static const uint32_t blocks[] = { 96u, 1024u }; /* AESND, ASND */
   for (unsigned i = 0; i < 2u; i++) {
      WII_CHECK(play_guest(1.0, blocks[i]) == 1u);
      WII_CHECK(s_stretch.jumps == 0u); /* untouched at full speed */
      WII_CHECK(play_guest(0.9, blocks[i]) <= 2u);
      WII_CHECK(play_guest(0.55, blocks[i]) <= 2u); /* OpenHCL on a Wii U */
      WII_CHECK(play_guest(0.4, blocks[i]) <= 3u);
   }
}
