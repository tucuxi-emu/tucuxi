/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file perf.h
 * @brief Interpreter throughput counters for a Wii U VM host.
 *
 * Guest time is the time spent inside wii_cpu_run (the interpreter plus the
 * device ticks it calls); wall time also includes presenting frames and
 * waiting for vsync. Reported values are fixed point with two decimals.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <coreinit/time.h>

#include "wii/cpu.h"

/**
 * @brief Counters for one guest run.
 *
 * @note The caller adds to `guest` around each wii_cpu_run() call and to
 *       `refreshes` once per display refresh; the rest is maintained here.
 */
typedef struct vm_perf
{
   OSTime start;               /**< Wall clock when the guest started. */
   OSTime guest;               /**< Time spent inside wii_cpu_run. */
   uint64_t first_instruction; /**< cpu->instructions at the start. */
   uint32_t refreshes;         /**< Display refreshes while the guest ran. */
   OSTime log_at;              /**< When the next interval report is due. */
   uint64_t log_instructions;  /**< cpu->instructions at the last report. */
   OSTime log_guest;           /**< `guest` at the last report. */
   uint32_t log_pictures;      /**< Guest pictures at the last report. */
   OSTime log_wall;            /**< Wall clock at the last report. */
   uint64_t log_tb;            /**< Guest timebase at the last report. */
   uint32_t log_refreshes;     /**< Display refreshes at the last report. */
   uint64_t speed_guest_us;    /**< Guest time in the intervals that count. */
   uint64_t speed_wall_us;     /**< Wall time in the intervals that count. */
   uint64_t paused_us;         /**< Wall time in the others (HOME Menu). */
   /** Intervals at 95% of full speed or more, 75%, 50%, and below. */
   uint32_t speed_bands[4];
} vm_perf;

/**
 * @brief Start counting from now and from the CPU's current instruction count.
 *
 * @param[out] perf Counters to reset.
 * @param cpu       The guest CPU about to run.
 */
void
vm_perf_start(vm_perf *perf, const wii_cpu *cpu);

/**
 * @brief Summarize the whole run in one line ending in a newline.
 *
 * Interpreter MIPS (instructions over guest time), guest pictures per
 * second over wall time, instructions per picture and how busy the interpreter kept
 * the core, for the result file and the log.
 *
 * @param perf   Counters since vm_perf_start().
 * @param cpu    The guest CPU.
 * @param pictures Pictures the guest showed (0 without graphics).
 * @param[out] out Receives the line, truncated to `size`.
 * @param size   Size of `out`.
 */
void
vm_perf_summary(const vm_perf *perf, const wii_cpu *cpu, uint32_t pictures, char *out,
                size_t size);

/**
 * @brief Report how fast the guest ran against a real Wii, in one line.
 *
 * Counts the two-second intervals of vm_perf_interval(). One in which the
 * screen was refreshed at less than half the usual rate counts as paused:
 * the HOME Menu is open and the guest waits.
 *
 * @param perf     Counters.
 * @param[out] out Receives the line, truncated to `size`.
 * @param size     Size of `out`.
 */
void
vm_perf_speed(const vm_perf *perf, char *out, size_t size);

/**
 * @brief Report MIPS and frame rate every two seconds.
 *
 * @param perf   Counters; the interval baseline moves on when a report is due.
 * @param cpu    The guest CPU.
 * @param pictures Pictures the guest showed so far.
 * @param refreshes Display refreshes so far.
 * @param[out] out Receives `mips=... guest_fps=... pictures=...` (no newline).
 * @param size   Size of `out`.
 *
 * @return true if an interval ended and `out` holds a report to log.
 */
bool
vm_perf_interval(vm_perf *perf, const wii_cpu *cpu, uint32_t pictures,
                 uint32_t refreshes, char *out, size_t size);
