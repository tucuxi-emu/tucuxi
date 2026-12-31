/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file profile.h
 * @brief A sampling profile of the thread that runs the guest.
 *
 * The guest's thread notes what it is doing in a ::wii_profile_mark, two plain
 * stores each time. Another CPU core reads the mark at intervals and counts
 * it here (`vm/profiler.h` on the Wii U), so the time of each kind of work is
 * its share of the samples. Nothing here reads a clock.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief What the guest's thread is doing. */
typedef enum wii_profile_phase
{
   WII_PROFILE_OTHER = 0, /**< Not marked. */
   WII_PROFILE_NATIVE,    /**< Recompiled code; detail: where the chain began. */
   WII_PROFILE_HELPER,    /**< An instruction in C; detail: the instruction. */
   WII_PROFILE_MEMORY,    /**< An access outside RAM; detail: its address. */
   WII_PROFILE_DISPATCH,  /**< Finding the next block. */
   WII_PROFILE_INTERPRET, /**< An interpreter step between blocks. */
   WII_PROFILE_COMPILE,   /**< Compiling a block. */
   WII_PROFILE_DEVICES,   /**< The device tick. */
   WII_PROFILE_GX,        /**< Decoding the guest's graphics commands. */
   WII_PROFILE_PUBLISH,   /**< Handing a frame over. */
   WII_PROFILE_WAIT,      /**< Waiting for real time to catch up. */
   WII_PROFILE_DRAW,      /**< The presenting thread draws on the same core. */
   WII_PROFILE_PHASES     /**< Number of phases. */
} wii_profile_phase;

/** @brief The note one core writes and another reads. */
typedef struct wii_profile_mark
{
   volatile uint32_t phase;  /**< A ::wii_profile_phase. */
   volatile uint32_t detail; /**< Depends on the phase. */
} wii_profile_mark;

/** @brief Note a new phase that has no detail of its own. */
static inline void
wii_profile_enter(wii_profile_mark *mark, wii_profile_phase phase)
{
   mark->phase = (uint32_t) phase;
}

/** @brief Note a new phase and its detail. */
static inline void
wii_profile_enter_detail(wii_profile_mark *mark, wii_profile_phase phase,
                         uint32_t detail)
{
   mark->detail = detail;
   mark->phase = (uint32_t) phase;
}

/** @brief Buckets for details; a power of two. */
#define WII_PROFILE_SLOTS 16384u
/** @brief Most time windows kept; later ones are counted in the totals only. */
#define WII_PROFILE_WINDOWS 360u

/** @brief Samples with one phase and detail. */
typedef struct wii_profile_slot
{
   uint32_t phase;  /**< A ::wii_profile_phase. */
   uint32_t key;    /**< What is counted together. */
   uint32_t detail; /**< One detail with this key. */
   uint32_t count;  /**< Samples; zero marks a free slot. */
} wii_profile_slot;

/** @brief One stretch of the run. */
typedef struct wii_profile_window
{
   uint32_t samples[WII_PROFILE_PHASES]; /**< Samples in each phase. */
   uint32_t instructions;                /**< Guest instructions run. */
   uint32_t ticks;                       /**< Guest timebase ticks passed. */
   uint32_t wall_us;                     /**< Real time passed. */
   uint32_t pictures;                    /**< Pictures the guest showed. */
   uint32_t vertices;                    /**< Vertices it drew. */
   uint32_t gpu_us;                      /**< The host waited for its graphics chip. */
   uint32_t drawn;                       /**< Refreshes it drew something in. */
} wii_profile_window;

/** @brief A profile. Large: give it static storage. */
typedef struct wii_profile
{
   uint32_t samples[WII_PROFILE_PHASES];            /**< Samples in each phase. */
   uint32_t dropped;                                /**< Details with no free slot. */
   wii_profile_slot slots[WII_PROFILE_SLOTS];       /**< Samples by detail. */
   wii_profile_window windows[WII_PROFILE_WINDOWS]; /**< The run in order. */
   uint32_t window_count;                           /**< Finished windows kept. */
   wii_profile_window current;                      /**< The window being filled. */
} wii_profile;

/** @brief Clear a profile. */
void
wii_profile_init(wii_profile *profile);

/**
 * @brief Count one sample.
 *
 * Instructions are grouped by operation, addresses outside RAM by register.
 *
 * @param profile Profile to add to.
 * @param phase   A ::wii_profile_phase; other values count as OTHER.
 * @param detail  The mark's detail; ignored for phases without one.
 */
void
wii_profile_add(wii_profile *profile, uint32_t phase, uint32_t detail);

/**
 * @brief End the current window and start the next.
 *
 * @param profile      Profile.
 * @param instructions Guest instructions run in the window.
 * @param ticks        Guest timebase ticks (60.75 MHz) that passed in it.
 * @param wall_us      Real time it took.
 * @param pictures     Pictures the guest showed in it.
 * @param vertices     Vertices it drew.
 * @param gpu_us       Time the host waited for its graphics chip to finish.
 * @param drawn        Refreshes the host drew something in.
 */
void
wii_profile_end_window(wii_profile *profile, uint32_t instructions,
                       uint32_t ticks, uint32_t wall_us, uint32_t pictures,
                       uint32_t vertices, uint32_t gpu_us, uint32_t drawn);

/**
 * @brief Write the profile as text.
 *
 * @param profile Profile.
 * @param top     Details to list for each phase, at most 32.
 * @param out     Buffer, always terminated.
 * @param size    Its size.
 *
 * @return Characters written, without the terminator.
 */
size_t
wii_profile_report(const wii_profile *profile, unsigned top, char *out,
                   size_t size);

#ifdef __cplusplus
}
#endif
