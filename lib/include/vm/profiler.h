/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file profiler.h
 * @brief Samples what the guest's thread is doing, from another core.
 *
 * With the recompiler the guest shares core 1 with the presenting thread and
 * core 2 only compiles shaders. A small thread there wakes about 1000 times a
 * second, reads the guest CPU's mark (`wii/profile.h`) and counts it. The
 * interval varies so that it does not run in step with frames or audio.
 *
 * The presenting thread interrupts the guest without touching its mark, so it
 * sets `drawing` while it draws; those samples count as DRAW. Interrupts and
 * the system's own threads are not told apart: their time falls to whatever
 * the guest was doing.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <coreinit/thread.h>

#include "wii/cpu.h"
#include "wii/profile.h"

/** @brief Seconds in each window of the report. */
#define VM_PROFILER_WINDOW_SECONDS 10u

/** @brief Counters other threads keep, read for each window; any may be NULL. */
typedef struct vm_profiler_counters
{
   const volatile uint32_t *drawing;  /**< Nonzero while drawing. */
   const volatile uint32_t *pictures; /**< Pictures the guest showed. */
   const volatile uint32_t *vertices; /**< Vertices it drew. */
   const volatile uint32_t *gpu_us;   /**< Time waited for the graphics chip. */
   const volatile uint32_t *drawn;    /**< Refreshes something was drawn in. */
} vm_profiler_counters;

/** @brief The sampler and what it counted. Large: give it static storage. */
typedef struct vm_profiler
{
   OSThread thread;                  /**< The sampling thread. */
   const wii_cpu *cpu;               /**< Guest CPU; not owned. */
   vm_profiler_counters counters;    /**< Not owned. */
   uint32_t stop;                    /**< Asks the thread to end (atomic). */
   bool started;                     /**< The thread exists. */
   wii_profile profile;              /**< The samples. */
   uint8_t stack[16u * 1024u] __attribute__((aligned(16)));
} vm_profiler;

/**
 * @brief Start sampling.
 *
 * @param profiler Storage; must not move until vm_profiler_stop().
 * @param cpu      Guest CPU; must outlive the sampling.
 * @param counters Counters; must outlive the sampling.
 * @param core     Core to sample from; not the guest's.
 * @param priority Thread priority.
 *
 * @return false if the thread could not be created.
 */
bool
vm_profiler_start(vm_profiler *profiler, const wii_cpu *cpu,
                  const vm_profiler_counters *counters, unsigned core, int priority);

/** @brief Stop sampling and wait for the thread. Safe if it never started. */
void
vm_profiler_stop(vm_profiler *profiler);
