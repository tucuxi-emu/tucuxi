/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Single-producer single-consumer byte ring.
 */

#include "gx/ring.h"

#include <stddef.h>
#include <string.h>

bool
gx_ring_init(gx_ring *ring, uint8_t *bytes, uint32_t capacity)
{
   if (ring == NULL || bytes == NULL || capacity == 0 ||
       (capacity & (capacity - 1u)) != 0) {
      return false;
   }
   ring->bytes = bytes;
   ring->capacity = capacity;
   ring->head = 0;
   ring->tail = 0;
   return true;
}

uint32_t
gx_ring_write(gx_ring *ring, const uint8_t *bytes, uint32_t length)
{
   const uint32_t tail = __atomic_load_n(&ring->tail, __ATOMIC_RELAXED);
   const uint32_t head = __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE);
   const uint32_t room = ring->capacity - (tail - head);
   const uint32_t count = length < room ? length : room;
   const uint32_t at = tail & (ring->capacity - 1u);
   const uint32_t first = count < ring->capacity - at ? count : ring->capacity - at;

   if (count == 0) {
      return 0;
   }
   memcpy(ring->bytes + at, bytes, first);
   memcpy(ring->bytes, bytes + first, count - first);
   __atomic_store_n(&ring->tail, tail + count, __ATOMIC_RELEASE);
   return count;
}

uint32_t
gx_ring_peek(const gx_ring *ring, uint8_t *out, uint32_t size)
{
   const uint32_t head = __atomic_load_n(&ring->head, __ATOMIC_RELAXED);
   const uint32_t tail = __atomic_load_n(&ring->tail, __ATOMIC_ACQUIRE);
   const uint32_t used = tail - head;
   const uint32_t count = size < used ? size : used;
   const uint32_t at = head & (ring->capacity - 1u);
   const uint32_t first = count < ring->capacity - at ? count : ring->capacity - at;

   if (count == 0) {
      return 0;
   }
   memcpy(out, ring->bytes + at, first);
   memcpy(out + first, ring->bytes, count - first);
   return count;
}

void
gx_ring_consume(gx_ring *ring, uint32_t length)
{
   const uint32_t head = __atomic_load_n(&ring->head, __ATOMIC_RELAXED);
   __atomic_store_n(&ring->head, head + length, __ATOMIC_RELEASE);
}

uint32_t
gx_ring_used(const gx_ring *ring)
{
   const uint32_t tail = __atomic_load_n(&ring->tail, __ATOMIC_RELAXED);
   return tail - __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE);
}
