/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file dsp_mixer.h
 * @brief High-level emulation of libogc's sound programs, ASND and AESND.
 *
 * @defgroup wii_dsp_mixer Homebrew DSP mixers
 * @{
 *
 * Homebrew uploads its own program to the DSP. Nearly all of it is one of
 * libogc's two mixers, which this module carries out without running DSP
 * code (ADR 0015). Both work alike: the CPU mails the address of a 64-byte
 * voice block once, then for every block of output fills it in and mails
 * "first voice", "next voice" for each other voice, and "send". The program
 * answers each with 0xDCD10004 and an interrupt.
 *
 * | | ASND | AESND |
 * |---|---|---|
 * | Block address follows | 0x0123 | 0xFACE0080 |
 * | First voice (clears the mix) | 0x0111 | 0xFACE0010 |
 * | First voice over the output buffer | 0x0112 | - |
 * | Next voice | 0x0222 | 0xFACE0020 |
 * | Send the mix to the output buffer | 0x0666 | 0xFACE0100 |
 * | End (answers 0xDCD10003) | 0x0999 | 0xFACEDEAD |
 * | Stereo samples per block, 48 kHz | 1024 | 96 |
 *
 * Neither interpolates: a sample is held until the next one is due. The
 * output has the right channel first, as the audio DMA expects.
 */

#pragma once

#include "wii/memory.h"
#include "wii/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Stereo samples in ASND's mix, the larger of the two. */
#define WII_DSP_MIXER_SAMPLES 1024u

/** @brief Which mixer an uploaded program is. */
typedef enum wii_dsp_mixer_kind
{
   WII_DSP_MIXER_NONE = 0, /**< Neither. */
   WII_DSP_MIXER_ASND,
   WII_DSP_MIXER_AESND
} wii_dsp_mixer_kind;

/** @brief What the program answers to a mail. */
typedef enum wii_dsp_mixer_reply
{
   WII_DSP_MIXER_SILENT = 0, /**< Nothing. */
   WII_DSP_MIXER_DONE,       /**< 0xDCD10004: ready for the next command. */
   WII_DSP_MIXER_ENDED       /**< 0xDCD10003: the task is finished. */
} wii_dsp_mixer_reply;

/** @brief A mixer's state. */
typedef struct wii_dsp_mixer
{
   wii_dsp_mixer_kind kind;
   /* What differs between ASND's versions, read from the program. */
   uint16_t format_mask; /**< Format bits in a voice's flags: 7, or 3. */
   uint16_t pause_flag;  /**< The flag that pauses a voice. */
   uint16_t loop_flag;   /**< The flag that repeats the second buffer. */
   bool swapped;         /**< Stereo samples have the right channel first. */

   bool address_next;      /**< The next mail is the voice block's address. */
   uint32_t block_address; /**< Physical address of the voice block. */
   uint8_t block[64];      /**< The program's copy of it. */
   /** The mix, right and left interleaved. */
   int16_t mix[WII_DSP_MIXER_SAMPLES * 2u];

   /* Diagnostics. */
   uint32_t voices;  /**< Voices mixed. */
   uint32_t outputs; /**< Blocks sent. */
   uint32_t unknown; /**< Mails neither program knows. */
   uint32_t peak;    /**< Largest absolute sample sent. */
} wii_dsp_mixer;

/**
 * @brief Work out which mixer an uploaded program is, and reset it.
 *
 * Looks for the instructions that compare the mails, so a version nobody has
 * listed is recognised too, and reads the flags that differ between ASND's
 * versions out of the program.
 *
 * @param[out] mixer Mixer to set up.
 * @param memory     Guest address space.
 * @param address    Physical address of the program.
 * @param length     Its length in bytes.
 *
 * @return false, with kind ::WII_DSP_MIXER_NONE, for any other program.
 */
bool
wii_dsp_mixer_identify(wii_dsp_mixer *mixer, wii_memory *memory, uint32_t address,
                       uint32_t length);

/** @brief Carry out a mail from the CPU. */
wii_dsp_mixer_reply
wii_dsp_mixer_mail(wii_dsp_mixer *mixer, wii_memory *memory, uint32_t mail);

#ifdef __cplusplus
}
#endif

/** @} */
