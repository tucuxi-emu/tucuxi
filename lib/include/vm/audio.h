/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file audio.h
 * @brief The guest's sound on the TV and the GamePad.
 *
 * Takes the blocks the guest's audio DMA plays (wii_dsp_set_audio_sink()) and
 * plays them through two looping AX voices, left and right, from a ring
 * buffer (wii/audio_ring.h). The guest's thread fills the ring; AX's 3 ms
 * callback starts, stops and paces the voices. The sound of a guest below full
 * speed is stretched (wii/audio_stretch.h); below a third of it there are
 * gaps.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "wii/dsp.h"
#include "wii/memory.h"

/**
 * @brief Start AX and play `dsp`'s audio DMA from now on.
 *
 * Only one guest can be heard at a time. Call before the guest runs, on the
 * core that runs the main thread: AX calls back on that core.
 *
 * @return false if AX has no voices to give; the guest then runs silently.
 */
bool
vm_audio_init(wii_dsp *dsp, wii_memory *guest);

/**
 * @brief Stop playing and shut AX down. The guest must have stopped.
 *
 * Safe without a successful vm_audio_init().
 */
void
vm_audio_shutdown(void);

/** @brief Times the sound started (more than one: gaps), samples dropped, and
 * places where it was stretched or shortened. */
void
vm_audio_stats(uint32_t *starts, uint32_t *dropped, uint32_t *jumps);
