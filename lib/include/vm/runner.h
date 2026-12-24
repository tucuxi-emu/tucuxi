/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file runner.h
 * @brief The guest on its own core, handing frames to the presenting thread.
 *
 * ADR 0007 (revising ADR 0002's cores): the program's main thread keeps
 * ProcUI and GX2 on core 1 (as every Wii U app does, which avoids
 * coordinating ProcUI's foreground release across cores), and the runner
 * starts a thread on the core it is given (2 with the interpreter; 1 with the
 * recompiler, whose code runs only there) that runs the guest one frame at a
 * time (vm_display_run_frame()) and publishes each completed frame
 * (vm_display_publish()). The threads meet only at frame boundaries, through
 * the display's queues, and through a few atomic status words.
 *
 * The runner stops on its own when the guest halts (anything but the step
 * limit) or has run `max_steps`, or when vm_runner_stop() asks it to. It
 * reports through callbacks on the guest thread, so a host can log and write
 * results without touching guest state from another thread.
 *
 * Part of `tucuxi_vm_gx`.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <coreinit/thread.h>

#include "vm/display.h"
#include "vm/machine.h"
#include "vm/perf.h"

/** @brief Bytes of stack for the guest thread. */
#define VM_RUNNER_STACK_SIZE (512u * 1024u)

/**
 * @brief Called on the guest thread with a two-second throughput report.
 *
 * @param ctx  The context given to vm_runner_start().
 * @param text `mips=... guest_fps=... frames=...` (vm_perf_interval()).
 */
typedef void (*vm_runner_interval_fn)(void *ctx, const char *text);

/**
 * @brief Called once on the guest thread when the run ends.
 *
 * `perf->refreshes` holds the display refreshes that passed while the guest ran,
 * drawn or not. The guest and its devices are idle and safe to read.
 *
 * @param ctx    The context given to vm_runner_start().
 * @param reason Why the guest stopped (WII_HALT_STEP_LIMIT for the step
 *               budget or a stop request).
 * @param perf   Counters for the run.
 */
typedef void (*vm_runner_done_fn)(void *ctx, wii_halt_reason reason, vm_perf *perf);

/**
 * @brief The guest thread and its status.
 *
 * @note Large (its stack is inside): give it static storage. `running`,
 *       `reason` and `stop` are shared between threads and accessed only
 *       with atomics, through the functions below.
 */
typedef struct vm_runner
{
   OSThread thread;                     /**< The guest thread. */
   vm_machine *machine;                 /**< Started machine. */
   vm_display *display;                 /**< Display the frames go to. */
   uint64_t max_steps;                  /**< Instruction budget for the run. */
   vm_runner_interval_fn interval;      /**< Throughput reports, or NULL. */
   vm_runner_done_fn done;              /**< End-of-run report, or NULL. */
   void *ctx;                           /**< Argument for the callbacks. */
   uint32_t running;                    /**< 1 while the guest runs (atomic). */
   uint32_t reason;                     /**< Final #wii_halt_reason (atomic). */
   uint32_t stop;                       /**< Set to ask the guest to stop (atomic). */
   bool started;                        /**< The thread was created. */
   OSTime callback_time;                /**< Time in the interval callback (guest thread). */
   OSTime frame_time;                   /**< Time in vm_display_run_frame (guest thread). */
   OSTime pace_time;                    /**< Wall time of the pacing anchor. */
   uint64_t pace_tb;                    /**< Guest timebase at the pacing anchor. */
   OSTime pace_sleep;                   /**< Time slept to keep to real time. */
   uint8_t stack[VM_RUNNER_STACK_SIZE] __attribute__((aligned(16)));
} vm_runner;

/**
 * @brief Start the guest thread on `core`, one priority step below the
 * calling thread, so a guest that never waits cannot starve it.
 *
 * @param[out] runner Runner to set up; must not move until vm_runner_join().
 * @param machine     Started machine (vm_machine_start()).
 * @param display     Display from vm_display_init().
 * @param core        CPU core for the guest, 0-2.
 * @param max_steps   Instruction budget; the run ends after it.
 * @param interval    Throughput reports, or NULL.
 * @param done        End-of-run report, or NULL.
 * @param ctx         Argument for the callbacks.
 *
 * @return false if the thread could not be created.
 */
bool
vm_runner_start(vm_runner *runner, vm_machine *machine, vm_display *display, unsigned core,
                uint64_t max_steps, vm_runner_interval_fn interval, vm_runner_done_fn done,
                void *ctx);

/** @brief true while the guest is still running. Any thread. */
bool
vm_runner_running(const vm_runner *runner);

/** @brief The reason the guest stopped, once vm_runner_running() is false. */
wii_halt_reason
vm_runner_reason(const vm_runner *runner);

/** @brief Ask the guest to stop at its next frame boundary. Any thread. */
void
vm_runner_stop(vm_runner *runner);

/**
 * @brief Stop the guest if it still runs and wait for its thread to end.
 *
 * Call it on the presenting thread before tearing down the display or the
 * machine. Safe if the thread never started.
 */
void
vm_runner_join(vm_runner *runner);
