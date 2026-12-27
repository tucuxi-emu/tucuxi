/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file gx_worker.h
 * @brief The thread that decodes the guest's GX commands on another core
 *        (ADR 0016).
 *
 * All functions are for the guest's thread, or for whoever owns the device
 * while the guest does not run.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <coreinit/event.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>

#include "wii/gpu.h"
#include "wii/profile.h"

/** @brief Bytes of the hand-over ring; a power of two. The worker keeps
 *  up with this size; 1 MiB made no difference in ClassiCube. */
#define VM_GX_RING_SIZE (256u * 1024u)
/** @brief Bytes of the worker's decode buffer: no less than the capture. */
#define VM_GX_STAGING_SIZE (256u * 1024u)

/** @brief The thread and its buffers. Large: give it static storage. */
typedef struct vm_gx_worker
{
   OSThread thread;
   OSEvent work;             /**< Bytes handed over, or stop. */
   OSEvent progress;         /**< The worker did something. */
   wii_gpu *gpu;
   wii_profile_mark *mark;   /**< The guest thread's, set while it waits. */
   uint32_t stop;            /**< Asks the thread to end (atomic). */
   bool started;             /**< The thread exists and is attached. */
   bool ran;                 /**< It started at some point (for reports). */
   unsigned core;            /**< Core it was started on. */
   OSTime busy;              /**< Time decoding (worker; read after a sync). */
   OSTime waking;            /**< Time the guest spent waking the thread. */
   uint8_t ring[VM_GX_RING_SIZE];
   uint8_t staging[VM_GX_STAGING_SIZE];
   uint8_t stack[64u * 1024u] __attribute__((aligned(16)));
} vm_gx_worker;

/**
 * @brief Start the thread and hand it the device's decoding.
 *
 * @param worker Storage; must not move until vm_gx_worker_stop().
 * @param gpu    Initialized device.
 * @param mark   Profile mark of the guest's thread.
 * @param core   Core to decode on; not the guest's.
 *
 * @return false if it could not start; decoding stays synchronous.
 */
bool
vm_gx_worker_start(vm_gx_worker *worker, wii_gpu *gpu, wii_profile_mark *mark, unsigned core);

/** @brief Sync, end the thread and decode synchronously again. Safe if it
 *         never started. */
void
vm_gx_worker_stop(vm_gx_worker *worker);
