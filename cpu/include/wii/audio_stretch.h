/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file audio_stretch.h
 * @brief Makes the sound of a slow guest last longer without lowering it.
 *
 * @defgroup wii_audio_stretch Audio stretching
 * @{
 *
 * A guest at half speed makes half the sound a host plays, and no buffer
 * fills that hole. This repeats short pieces instead (a WSOLA time stretch):
 * now and then it steps back by about 10 ms, to the place that looks most
 * like what would have come next, and fades over to it. The pitch stays. At
 * full speed the samples pass unchanged.
 *
 * It runs on the guest's thread, between the audio DMA and the
 * wii_audio_ring.
 */
#pragma once

#include "wii/audio_ring.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Samples per channel that wii_audio_stretch_get() makes at a time. */
#define WII_AUDIO_STRETCH_BLOCK 480u
/** @brief Most samples one wii_audio_stretch_put() takes. */
#define WII_AUDIO_STRETCH_INPUT 512u
/** @brief Longest and shortest result, relative to the input. */
#define WII_AUDIO_STRETCH_MAX 3.0f
#define WII_AUDIO_STRETCH_MIN 0.8f
/** @brief Samples per channel held, including some already played. */
#define WII_AUDIO_STRETCH_HELD 8192u

/** @brief The stretcher. */
typedef struct wii_audio_stretch
{
   int16_t left[WII_AUDIO_STRETCH_HELD];  /**< Input, host byte order. */
   int16_t right[WII_AUDIO_STRETCH_HELD]; /**< The other channel. */
   uint32_t count;       /**< Samples held. */
   uint32_t next;        /**< Where the output so far would go on. */
   float wanted;         /**< Where it should be for `factor`. */
   float factor;         /**< Output length for each input sample. */
   float made;           /**< Recent input, fading (for the factor). */
   float used;           /**< What the voice played in the same time. */
   uint32_t last_played; /**< The ring's count at the last update. */
   uint32_t jumps;       /**< Times it stepped back or forward. */
} wii_audio_stretch;

/** @brief Start with no input and a factor of 1. */
void
wii_audio_stretch_init(wii_audio_stretch *stretch);

/**
 * @brief Add samples from the audio DMA.
 *
 * Take all blocks with wii_audio_stretch_get() before the next call.
 *
 * @param stretch The stretcher.
 * @param samples Big-endian 16-bit stereo, the right channel first.
 * @param count   Stereo samples, at most WII_AUDIO_STRETCH_INPUT.
 */
void
wii_audio_stretch_put(wii_audio_stretch *stretch, const uint8_t *samples, uint32_t count);

/**
 * @brief Make the next WII_AUDIO_STRETCH_BLOCK samples of each channel.
 * @return false if that needs more input.
 */
bool
wii_audio_stretch_get(wii_audio_stretch *stretch, int16_t *left, int16_t *right);

/**
 * @brief Choose the factor from how fast the voice empties the ring.
 *
 * @param stretch The stretcher.
 * @param ring    The ring its output goes to.
 * @param made    Samples the guest made since the last call.
 */
void
wii_audio_stretch_follow(wii_audio_stretch *stretch, const wii_audio_ring *ring, uint32_t made);

/** @} */

#ifdef __cplusplus
}
#endif
