/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file audio_ring.h
 * @brief Ring buffer between the guest's audio DMA and a looping host voice.
 *
 * @defgroup wii_audio_ring Audio ring
 * @{
 *
 * The guest produces sound in bursts, a frame's worth at a time, and stops
 * when it is behind; a host voice plays without a break. This holds the
 * samples in between and decides when the voice runs. It calls no host audio
 * library, so that part can be tested on any machine.
 *
 * Two threads use it: the guest's calls wii_audio_ring_write() and
 * wii_audio_ring_commit(), the host's audio callback wii_audio_ring_frame().
 */
#pragma once

#include "wii/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Samples per channel in the ring; a power of two (341 ms at 48 kHz). */
#define WII_AUDIO_RING_SIZE 16384u
/** @brief Fill at which the voice starts, and which it then keeps (96 ms). */
#define WII_AUDIO_RING_TARGET 4608u
/** @brief Fill below which the voice stops: more than two callbacks of 3 ms. */
#define WII_AUDIO_RING_LOW 384u

/** @brief What the voice has to do after wii_audio_ring_frame(). */
typedef enum wii_audio_ring_action
{
   WII_AUDIO_RING_KEEP = 0, /**< Go on as it is. */
   WII_AUDIO_RING_START,    /**< Play from wii_audio_ring_position(). */
   WII_AUDIO_RING_STOP      /**< Fall silent: the guest is late or done. */
} wii_audio_ring_action;

/** @brief The ring. The sample arrays belong to the caller. */
typedef struct wii_audio_ring
{
   int16_t *left;    /**< WII_AUDIO_RING_SIZE samples in host byte order. */
   int16_t *right;   /**< The other channel. */
   uint32_t written; /**< Samples committed since the start; wraps. */
   uint32_t played;  /**< Samples the voice has passed; wraps. */
   uint32_t rate;    /**< The guest's sample rate, 48000 or 32000 Hz. */
   bool playing;     /**< Whether the voice runs. */
   float fill;       /**< Smoothed fill in samples, for the speed. */
   uint32_t starts;  /**< Times the voice started; more than one means gaps. */
   uint32_t dropped; /**< Samples that found no room. */
} wii_audio_ring;

/** @brief Set up an empty, silent ring over two arrays of WII_AUDIO_RING_SIZE. */
void
wii_audio_ring_init(wii_audio_ring *ring, int16_t *left, int16_t *right);

/**
 * @brief Store samples after the committed ones, without publishing them.
 *
 * A host whose audio hardware reads memory directly can flush its cache
 * before wii_audio_ring_commit(). Call it once per commit.
 *
 * @param ring  The ring.
 * @param left  Samples in host byte order.
 * @param right The other channel.
 * @param count Samples in each.
 * @param rate  Their rate in Hz.
 * @return Samples stored, fewer than `count` if the ring is full.
 */
uint32_t
wii_audio_ring_write(wii_audio_ring *ring, const int16_t *left, const int16_t *right,
                     uint32_t count, uint32_t rate);

/** @brief Let the voice play the `count` samples just written. */
void
wii_audio_ring_commit(wii_audio_ring *ring, uint32_t count);

/**
 * @brief Follow the voice; call it once per audio callback.
 *
 * @param ring   The ring.
 * @param offset The voice's position in the arrays; ignored while it is
 *               stopped.
 */
wii_audio_ring_action
wii_audio_ring_frame(wii_audio_ring *ring, uint32_t offset);

/** @brief Index in the arrays at which the voice starts. */
uint32_t
wii_audio_ring_position(const wii_audio_ring *ring);

/**
 * @brief Samples to play per second.
 *
 * The guest's rate, at most 0.5% faster or slower: the guest's clock and the
 * audio hardware's are not the same, and this keeps the ring from slowly
 * running empty or full.
 */
float
wii_audio_ring_speed(const wii_audio_ring *ring);

/** @} */

#ifdef __cplusplus
}
#endif
