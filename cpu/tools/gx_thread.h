/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief A wii_gpu worker on a POSIX thread, for the host tools and tests.
 *        The Wii U's is lib/source/gx_worker.c.
 */

#pragma once

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#include "wii/gpu.h"

/** The thread and what the two sides sleep on. Large: give it static or heap
 *  storage. */
typedef struct gx_thread
{
   wii_gpu *gpu;
   pthread_t thread;
   pthread_mutex_t mutex;
   pthread_cond_t work;     /**< Bytes handed over, or stop. */
   pthread_cond_t progress; /**< The worker did something. */
   bool woken;              /**< Under mutex. */
   bool stop;               /**< Under mutex. */
   uint64_t steps;          /**< Under mutex: steps that did something. */
   uint64_t seen;           /**< The guest's thread: steps at its last wait. */
   uint8_t ring[256u * 1024u];
   uint8_t staging[256u * 1024u];
} gx_thread;

/**
 * Attach a worker to @p gpu and start it.
 *
 * @param thread    State, any contents.
 * @param gpu       Initialized device.
 * @param ring_size Bytes of the ring to use: a power of two, at most the
 *                  storage (small ones are for tests).
 *
 * @return false if it could not start; decoding stays synchronous.
 */
bool
gx_thread_start(gx_thread *thread, wii_gpu *gpu, uint32_t ring_size);

/** Sync, stop and join the thread, and detach it from the device. */
void
gx_thread_stop(gx_thread *thread);
