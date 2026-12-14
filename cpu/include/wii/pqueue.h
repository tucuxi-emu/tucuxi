/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file pqueue.h
 * @brief Fixed-capacity priority queue for IOS work.
 *
 * @defgroup wii_pqueue Priority queue
 * @{
 *
 * A binary min-heap ordered by (priority, sequence). Lower priority values run
 * first; equal priorities are FIFO because the sequence number is assigned at
 * push time. The queue never allocates; the caller supplies storage.
 */

#pragma once

#include "wii/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief One queued work item. */
typedef struct wii_pqueue_item
{
   /** Lower values run first. */
   uint32_t priority;
   /** Insertion order, used to break priority ties. */
   uint64_t sequence;
   /** Caller payload. */
   uint32_t payload;
} wii_pqueue_item;

/** @brief Fixed-capacity binary heap. */
typedef struct wii_pqueue
{
   /** Caller-owned storage. */
   wii_pqueue_item *items;
   /** Number of usable slots. */
   size_t capacity;
   /** Current number of items. */
   size_t size;
   /** Next sequence number. */
   uint64_t next_sequence;
} wii_pqueue;

/**
 * @brief Initialise a queue over caller-provided storage.
 *
 * @param queue    Queue object.
 * @param storage  Array of at least @p capacity items.
 * @param capacity Number of slots; must be greater than zero.
 *
 * @return true on success.
 */
bool
wii_pqueue_init(wii_pqueue *queue, wii_pqueue_item *storage, size_t capacity);

/**
 * @brief Push a work item.
 *
 * @param queue    Queue.
 * @param priority Lower runs first.
 * @param payload  Caller value.
 *
 * @return false if the queue is full.
 */
bool
wii_pqueue_push(wii_pqueue *queue, uint32_t priority, uint32_t payload);

/**
 * @brief Remove the highest-priority item.
 *
 * @param queue      Queue.
 * @param[out] payload Receives the item payload.
 *
 * @return false if the queue is empty.
 */
bool
wii_pqueue_pop(wii_pqueue *queue, uint32_t *payload);

/**
 * @brief Inspect the highest-priority item without removing it.
 *
 * @param queue      Queue.
 * @param[out] payload Receives the item payload.
 *
 * @return false if the queue is empty.
 */
bool
wii_pqueue_peek(const wii_pqueue *queue, uint32_t *payload);

/** @brief Number of queued items. */
size_t
wii_pqueue_size(const wii_pqueue *queue);

#ifdef __cplusplus
}
#endif

/** @} */
