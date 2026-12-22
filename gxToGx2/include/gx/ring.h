/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief A byte ring between one producer thread and one consumer thread.
 *
 * Only aligned 32-bit loads and stores with acquire and release ordering
 * cross the threads: there is no read-modify-write atomic, which Espresso
 * handles badly. The producer's release makes the bytes, and everything it
 * wrote before them, visible to the consumer; the consumer's release of the
 * space makes everything it did with them visible to the producer.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/** The ring. `head` and `tail` count bytes and wrap at 2^32. */
typedef struct gx_ring
{
   uint8_t *bytes;    /**< Caller-owned storage. */
   uint32_t capacity; /**< Size of @ref bytes, a power of two. */
   uint32_t head;     /**< Bytes consumed; written by the consumer. */
   uint32_t tail;     /**< Bytes produced; written by the producer. */
} gx_ring;

/**
 * Bind an empty ring to storage. Call before either thread uses it.
 *
 * @return false for NULL arguments or a capacity that is not a power of two.
 */
bool
gx_ring_init(gx_ring *ring, uint8_t *bytes, uint32_t capacity);

/**
 * Producer: append as much of @p bytes as there is room for.
 *
 * @return Bytes appended, 0 when the ring is full.
 */
uint32_t
gx_ring_write(gx_ring *ring, const uint8_t *bytes, uint32_t length);

/**
 * Consumer: copy out the oldest bytes without releasing their space.
 *
 * @return Bytes copied, at most @p size; 0 when the ring is empty.
 */
uint32_t
gx_ring_peek(const gx_ring *ring, uint8_t *out, uint32_t size);

/** Consumer: release @p length bytes that gx_ring_peek() returned. */
void
gx_ring_consume(gx_ring *ring, uint32_t length);

/**
 * Producer: bytes not yet released. 0 means the consumer has finished with
 * everything written, and its work is visible to the caller.
 */
uint32_t
gx_ring_used(const gx_ring *ring);
