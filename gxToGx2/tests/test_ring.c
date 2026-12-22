/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The ring's arithmetic on one thread; cpu/tests/test_gpu_async.c runs it
 * between two. */
#include "test.h"

#include "gx/ring.h"

#include <stddef.h>

GX_TEST(ring_needs_a_power_of_two)
{
   gx_ring ring;
   uint8_t storage[12];

   GX_CHECK(!gx_ring_init(&ring, storage, 12));
   GX_CHECK(!gx_ring_init(&ring, storage, 0));
   GX_CHECK(!gx_ring_init(&ring, NULL, 8));
   GX_CHECK(gx_ring_init(&ring, storage, 8));
}

GX_TEST(ring_keeps_bytes_in_order_across_the_wrap_and_counter_overflow)
{
   gx_ring ring;
   uint8_t storage[8];
   uint8_t next_in = 0;
   uint8_t next_out = 0;

   GX_CHECK(gx_ring_init(&ring, storage, sizeof(storage)));
   ring.head = ring.tail = UINT32_MAX - 40u;
   for (unsigned i = 0; i < 100; i++) {
      uint8_t in[11];
      uint8_t out[3];
      for (unsigned k = 0; k < sizeof(in); k++) {
         in[k] = (uint8_t) (next_in + k);
      }
      next_in = (uint8_t) (next_in + gx_ring_write(&ring, in, sizeof(in)));
      GX_CHECK(gx_ring_used(&ring) == 8u);
      const uint32_t n = gx_ring_peek(&ring, out, sizeof(out));
      GX_CHECK(n == 3u);
      for (uint32_t k = 0; k < n; k++) {
         GX_CHECK(out[k] == next_out++);
      }
      /* Peeking releases nothing. */
      GX_CHECK(gx_ring_used(&ring) == 8u);
      gx_ring_consume(&ring, n);
      GX_CHECK(gx_ring_used(&ring) == 5u);
   }
}
