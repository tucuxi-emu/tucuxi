/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file ax.h
 * @brief High-level emulation of the DSP's AX audio command lists.
 *
 * @defgroup wii_ax AX command lists
 * @{
 *
 * The AX microcode mixes voices from a command list the CPU builds in main
 * memory. The DSP is taken to run AXWii, the Wii's version of the ucode: a
 * command list mixes one 3 ms frame of 96 stereo samples, and an OUTPUT
 * command writes the frame where the AI DMA engine plays it.
 *
 * This module runs those lists on the host. It reads and writes guest memory
 * directly (::wii_memory), follows the linked parameter blocks, decodes
 * PCM16, PCM8 and ADPCM voices, resamples them, mixes the main and auxiliary
 * channels, and writes the interleaved frame back to guest memory. The DSP
 * mailbox model calls it when the guest sends a command list and then reports
 * the ucode's DSP_SYNC and DSP_YIELD mails.
 *
 * Layouts follow the AXWii parameter block the guest's AX library uses. The
 * original GameCube AX layout and the Wii layout with per-millisecond update
 * records are recognised from the uploaded ucode's Ector hash; only AXWii
 * lists are executed for now. The DSP still answers the mailbox protocol for
 * other AX versions.
 */

#pragma once

#include "wii/memory.h"
#include "wii/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Samples in one AXWii frame (3 ms at 32 kHz). */
#define WII_AX_FRAME_SAMPLES 96u
/** @brief Samples in one AXWii Wiimote frame (18 per 3 ms). */
#define WII_AX_WM_SAMPLES 18u
/** @brief 16-bit words in a full AXWii parameter block. */
#define WII_AX_WII_PB_WORDS 147u

/** @brief Offsets in the full AXWii parameter block, in 16-bit words.
 *
 * The guest's ucode version decides which of these fields are present; see
 * wii_ax_set_crc(). The offsets name the full (newest) layout, which is also
 * the one used when a title's ucode is unknown.
 */
enum wii_ax_wii_pb_offset
{
   WII_AX_WII_PB_NEXT = 0,          /**< Next parameter block address, high word. */
   WII_AX_WII_PB_THIS = 2,          /**< This parameter block address, high word. */
   WII_AX_WII_PB_SRC_TYPE = 4,      /**< Sample-rate conversion: 0 polyphase, 1 linear, 2 nearest. */
   WII_AX_WII_PB_COEF_SELECT = 5,   /**< Polyphase coefficient table. */
   WII_AX_WII_PB_MIXER_CONTROL = 6, /**< Mixer control, high word (low word follows). */
   WII_AX_WII_PB_RUNNING = 8,       /**< 1 while the voice plays. */
   WII_AX_WII_PB_IS_STREAM = 9,     /**< 1 for a stream, 0 for a one-shot voice. */
   WII_AX_WII_PB_MIXER = 10,        /**< Twelve VolumeData: main L/R/S, aux A/B/C L/R/S. */
   WII_AX_WII_PB_DPOP = 41,         /**< Twelve s16 depop values, same order as the mixer. */
   WII_AX_WII_PB_UPDATES = 53,      /**< Per-millisecond update counts and data pointer. */
   WII_AX_WII_PB_VOLUME = 58,       /**< Current volume, then its signed per-sample delta. */
   WII_AX_WII_PB_AUDIO = 60,        /**< Looping, sample format, loop/end/current addresses. */
   WII_AX_WII_PB_ADPCM = 68,        /**< Sixteen coefficients, gain, prediction state. */
   WII_AX_WII_PB_SRC = 88,          /**< Ratio, fractional position, four history samples. */
   WII_AX_WII_PB_ADPCM_LOOP = 95,   /**< Prediction state restored at the loop point. */
   WII_AX_WII_PB_LPF = 98,          /**< Low-pass filter: on, history, coefficients. */
   WII_AX_WII_PB_FILTER = 102,      /**< High-pass or biquad filter (newer ucodes). */
   WII_AX_WII_PB_REMOTE = 112,      /**< Wiimote voice enable. */
   WII_AX_WII_PB_REMOTE_MIXER = 114,/**< Eight Wiimote VolumeData. */
   WII_AX_WII_PB_REMOTE_DPOP = 122, /**< Eight Wiimote depop values. */
   WII_AX_WII_PB_REMOTE_SRC = 130,  /**< Wiimote resampler state. */
   WII_AX_WII_PB_REMOTE_IIR = 135,  /**< Wiimote filter (newer ucodes). */
};

/** @brief Which AX family a booted microcode belongs to. */
typedef enum wii_ax_variant
{
   WII_AX_VARIANT_GC, /**< GameCube AX: recognised, not run yet. */
   WII_AX_VARIANT_WII /**< AXWii: command lists are executed. */
} wii_ax_variant;

/** @brief AX mixer state and diagnostics. */
typedef struct wii_ax
{
   /** The AX family selected from the uploaded ucode's hash. */
   wii_ax_variant variant;
   /** The uploaded ucode's Ector hash, or 0 if it was not read. */
   uint32_t crc;
   /** True for the AXWii layouts with per-millisecond update records. */
   bool wii_updates;
   /** True when the Wiimote/filter section is the short high-pass form. */
   bool wii_small_filter;
   /** True for the newer AXWii filter behaviour. */
   bool wii_new_filter;

   /** The command list being run, in 16-bit words. */
   uint16_t cmdlist[512];
   /** Words in the command list. */
   unsigned cmdlist_words;
   /** Parameter block address for the old AXWii PB_ADDR/PROCESS pair. */
   uint32_t pb_address;

   /** Main, auxiliary and Wiimote mixing buffers, one 3 ms frame. */
   int32_t main_left[WII_AX_FRAME_SAMPLES];
   int32_t main_right[WII_AX_FRAME_SAMPLES];
   int32_t main_surround[WII_AX_FRAME_SAMPLES];
   int32_t auxa_left[WII_AX_FRAME_SAMPLES];
   int32_t auxa_right[WII_AX_FRAME_SAMPLES];
   int32_t auxa_surround[WII_AX_FRAME_SAMPLES];
   int32_t auxb_left[WII_AX_FRAME_SAMPLES];
   int32_t auxb_right[WII_AX_FRAME_SAMPLES];
   int32_t auxb_surround[WII_AX_FRAME_SAMPLES];
   int32_t auxc_left[WII_AX_FRAME_SAMPLES];
   int32_t auxc_right[WII_AX_FRAME_SAMPLES];
   int32_t auxc_surround[WII_AX_FRAME_SAMPLES];
   int32_t wm_main[4][WII_AX_WM_SAMPLES];
   int32_t wm_aux[4][WII_AX_WM_SAMPLES];

   /** Last auxiliary volume sent by a MIX command, per auxiliary bus. */
   uint16_t last_aux_volume[3];
   /** Last main volume sent by an OUTPUT command. */
   uint16_t last_main_volume;
   /** Compressor release position, in frames. */
   uint16_t compressor_position;

   /** Diagnostics: command lists run, voices processed, frames output. */
   uint32_t lists;
   uint32_t voices;
   uint32_t outputs;
   /** Voices that were running, and voices that actually mixed. */
   uint32_t running_voices;
   uint32_t mixed_voices;
   /** Largest absolute input sample decoded, and nonzero input samples. */
   uint32_t input_peak;
   uint32_t nonzero_inputs;
   /** The first running voice's sample address and format. */
   uint32_t sample_address;
   uint16_t sample_format_seen;
   /** Commands this model does not know. */
   uint32_t unknown_commands;
   /** Largest absolute sample written by an OUTPUT command. */
   uint32_t peak;
} wii_ax;

/** @brief Clear the mixer state and select the default (new AXWii) layout. */
void
wii_ax_init(wii_ax *ax);

/** @brief Clear the frame buffers and command list, keeping the ucode layout. */
void
wii_ax_reset(wii_ax *ax);

/**
 * @brief Select the parameter-block layout from an uploaded ucode's hash.
 *
 * @param ax   Mixer state.
 * @param crc  Ector hash of the uploaded microcode (0 when unreadable).
 * @param wii  True when the console is a Wii (unknown ucodes then default to
 *             AXWii, as Dolphin does).
 */
void
wii_ax_set_crc(wii_ax *ax, uint32_t crc, bool wii);

/**
 * @brief Run a command list from guest memory.
 *
 * @param ax      Mixer state, including the selected layout.
 * @param memory  Guest address space.
 * @param address Guest address of the first 16-bit command word.
 * @param words   Command list length, in 16-bit words.
 *
 * @return true if the list ran an OUTPUT command, so the DSP should send its
 *         DSP_SYNC mail. False when the list could not be read or does not
 *         apply to the selected layout.
 */
bool
wii_ax_run(wii_ax *ax, wii_memory *memory, uint32_t address, unsigned words);

#ifdef __cplusplus
}
#endif

/** @} */
