/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include "wii/audio_ring.h"

static int16_t s_left[WII_AUDIO_RING_SIZE];
static int16_t s_right[WII_AUDIO_RING_SIZE];
static int16_t s_block[WII_AUDIO_RING_SIZE + 1u];

static uint32_t
put(wii_audio_ring *ring, uint32_t count)
{
   const uint32_t stored = wii_audio_ring_write(ring, s_block, s_block, count, 48000u);
   wii_audio_ring_commit(ring, stored);
   return stored;
}

WII_TEST(audio_ring_splits_channels_and_wraps)
{
   wii_audio_ring ring;
   wii_audio_ring_init(&ring, s_left, s_right);
   ring.written = ring.played = 0xFFFFFFFFu; /* the counters wrap too */
   const int16_t left[2] = { 0x1234, 1 };
   const int16_t right[2] = { -32768, -2 };
   WII_CHECK(wii_audio_ring_write(&ring, left, right, 2, 32000u) == 2u);
   WII_CHECK(ring.written == 0xFFFFFFFFu); /* not published yet */
   wii_audio_ring_commit(&ring, 2);
   WII_CHECK(ring.written == 1u);
   WII_CHECK(s_right[WII_AUDIO_RING_SIZE - 1u] == -32768);
   WII_CHECK(s_left[WII_AUDIO_RING_SIZE - 1u] == 0x1234);
   WII_CHECK(s_right[0] == -2 && s_left[0] == 1);
   WII_CHECK(wii_audio_ring_speed(&ring) == 32000.0f);
}

WII_TEST(audio_ring_starts_at_the_target_and_stops_when_late)
{
   wii_audio_ring ring;
   wii_audio_ring_init(&ring, s_left, s_right);
   put(&ring, WII_AUDIO_RING_TARGET - 1u);
   WII_CHECK(wii_audio_ring_frame(&ring, 77) == WII_AUDIO_RING_KEEP);
   WII_CHECK(!ring.playing && ring.played == 0u);
   put(&ring, 1);
   WII_CHECK(wii_audio_ring_frame(&ring, 0) == WII_AUDIO_RING_START);
   WII_CHECK(wii_audio_ring_position(&ring) == 0u);
   WII_CHECK(wii_audio_ring_frame(&ring, 144) == WII_AUDIO_RING_KEEP);
   const uint32_t last = WII_AUDIO_RING_TARGET - WII_AUDIO_RING_LOW;
   WII_CHECK(wii_audio_ring_frame(&ring, last) == WII_AUDIO_RING_KEEP);
   WII_CHECK(wii_audio_ring_frame(&ring, last + 1u) == WII_AUDIO_RING_STOP);
   /* It goes on where it stopped, once there is enough again. */
   put(&ring, WII_AUDIO_RING_TARGET);
   WII_CHECK(wii_audio_ring_frame(&ring, 0) == WII_AUDIO_RING_START);
   WII_CHECK(wii_audio_ring_position(&ring) == last + 1u);
   WII_CHECK(ring.starts == 2u);
}

WII_TEST(audio_ring_recovers_when_the_voice_runs_past_the_end)
{
   wii_audio_ring ring;
   wii_audio_ring_init(&ring, s_left, s_right);
   put(&ring, WII_AUDIO_RING_TARGET);
   wii_audio_ring_frame(&ring, 0);
   WII_CHECK(wii_audio_ring_frame(&ring, WII_AUDIO_RING_TARGET + 500u) == WII_AUDIO_RING_STOP);
   WII_CHECK(ring.played == ring.written);
}

WII_TEST(audio_ring_drops_what_does_not_fit)
{
   wii_audio_ring ring;
   wii_audio_ring_init(&ring, s_left, s_right);
   WII_CHECK(put(&ring, WII_AUDIO_RING_SIZE + 1u) == WII_AUDIO_RING_SIZE);
   WII_CHECK(ring.dropped == 1u);
   WII_CHECK(put(&ring, 5) == 0u);
   /* A full ring is not mistaken for an empty one. */
   WII_CHECK(wii_audio_ring_frame(&ring, 0) == WII_AUDIO_RING_START);
   WII_CHECK(wii_audio_ring_frame(&ring, 0) == WII_AUDIO_RING_KEEP);
}

/* Ten minutes of a guest whose clock is off by 0.1%, delivering 1024 samples
 * (ASND) in bursts at 60 frames a second, against callbacks of 3 ms. */
static void
check_drift(double guest_clock)
{
   wii_audio_ring ring;
   wii_audio_ring_init(&ring, s_left, s_right);
   double made = 0.0;
   double voice = 0.0;
   uint32_t sent = 0;
   uint32_t frames = 0;
   for (uint32_t tick = 0; tick < 200000u; tick++) {
      const double ms = tick * 3.0;
      while (frames * (1000.0 / 60.0) <= ms) {
         frames++;
         made += 800.0 * guest_clock;
         while (sent + 1024u <= made) {
            put(&ring, 1024);
            sent += 1024u;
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
   WII_CHECK(ring.starts == 1u); /* no gap in all that time */
   WII_CHECK(ring.dropped == 0u);
}

WII_TEST(audio_ring_follows_a_clock_that_is_slightly_off)
{
   check_drift(1.001);
   check_drift(1.0);
   check_drift(0.999);
}
