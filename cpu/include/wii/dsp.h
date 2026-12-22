/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file dsp.h
 * @brief DSP registers and a high-level model of its mailbox protocol.
 *
 * @defgroup wii_dsp DSP registers
 * @{
 *
 * libogc's `__dsp_bootstrap` polls `DSPCSR` at 0xCC00500A for `ARINT`, so
 * the model reports ARINT set. It runs no DSP code. Instead it answers the
 * mailboxes as the DSP's programs would (as Dolphin's DSP HLE does):
 *
 * - Boot ROM, after a reset (DSPCSR RES): greets with 0x8071FEED when HALT is
 *   released, then takes the microcode upload mails (0x80F3A001 address,
 *   0x80F3A002 length, 0x80F3C002 IMEM address, 0x80F3B002 DMEM length, each
 *   followed by its value); 0x80F3D001 and the start PC boot the microcode.
 * - The init code __OSInitAudioSystem runs (DSPCSR DSPINIT cleared): greets
 *   with 0x80544348 when HALT is released.
 * - A booted microcode that is one of libogc's mixers, ASND or AESND, greets
 *   with 0xDCD10000 and is carried out by ::wii_dsp_mixer.
 * - Any other is taken to be AX, the SDK's audio microcode. It
 *   greets with DSP_INIT (0xDCD10000), answers resume (0xCDD10000) with
 *   0xDCD10001, answers a command list (0xBABExxxx, then its address) with
 *   DSP_YIELD (0xDCD10002) ::WII_DSP_YIELD_DELAY timebase ticks later, and
 *   returns to the ROM on reset (0xCDD10002). The uploaded microcode's Ector
 *   hash selects the AXWii parameter-block layout; command lists then mix
 *   their voices (see ::wii_ax) and an OUTPUT command sends DSP_SYNC
 *   (0xDCD10004). GameCube AX lists are recognised but not executed yet.
 *
 * Audio DMA (0xCC005030/32 address, 0xCC005036 length in 32-byte blocks,
 * bit 15 enable) hands each block to the audio sink, if there is one, when it
 * starts, and raises AIDINT then: the guest queues the next block from that
 * interrupt. Blocks last as long as their stereo samples do at 48 kHz, or at
 * 32 kHz while AICR RATE is set (wii_dsp_attach_ai()).
 *
 * Mail to the DSP is taken at once. Mail from the microcode sets DSPCSR
 * DSPINT (write 1 to clear). DSPINT and AIDINT raise the PI DSP interrupt
 * while DSPINTMSK or AIDINTMSK is set.
 */

#pragma once

#include "wii/ax.h"
#include "wii/dsp_mixer.h"
#include "wii/irq.h"
#include "wii/memory.h"
#include "wii/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief DSP register base. */
#define WII_DSP_BASE 0xCC005000u
/** @brief Size of the DSP register window. */
#define WII_DSP_SIZE 0x100u
/** @brief DSP control/status register offset (16-bit index 5). */
#define WII_DSP_CSR_OFFSET 0x0Au
/** @brief DSP ARINT bit. */
#define WII_DSP_CSR_ARINT 0x0020u
/** @brief DSP reset-in-progress bit. */
#define WII_DSP_CSR_RESET 0x0001u
/** @brief PI cause bit of the DSP interrupt. */
#define WII_IRQ_PI_DSP (1u << 6)
/** @brief Mails the DSP can hold for the CPU. */
#define WII_DSP_MAILS 8u
/** @brief Timebase ticks from a command list to AX's yield mail: Dolphin's
 *  160,000 CPU cycles (some games hang when it comes sooner). */
#define WII_DSP_YIELD_DELAY 13333u
/** @brief Timebase ticks a homebrew mixer takes to answer a command. */
#define WII_DSP_MIXER_DELAY 1000u

/** @brief What the DSP is running. */
typedef enum wii_dsp_program
{
   WII_DSP_ROM = 0, /**< Boot ROM: microcode upload protocol. */
   WII_DSP_INIT,    /**< __OSInitAudioSystem's init code. */
   WII_DSP_AX,      /**< A booted microcode, taken to be AX. */
   WII_DSP_MIXER    /**< A booted microcode that is ASND or AESND. */
} wii_dsp_program;

/**
 * @brief Receives each block the audio DMA starts to play.
 *
 * @param ctx     As given to wii_dsp_set_audio_sink().
 * @param address Physical address of big-endian 16-bit stereo samples, the
 *                right channel first.
 * @param bytes   The block's length; a multiple of 32.
 * @param rate    48000 or 32000 Hz.
 */
typedef void (*wii_dsp_audio_fn)(void *ctx, uint32_t address, uint32_t bytes, uint32_t rate);

/** @brief A mail waiting for the CPU. */
typedef struct wii_dsp_mail
{
   uint32_t mail;
   bool interrupt;   /**< Sets DSPINT when it reaches the mailbox. */
   uint64_t ready;   /**< Timebase from which the CPU can see it. */
} wii_dsp_mail;

/** @brief DSP register state. */
typedef struct wii_dsp
{
   /** 16-bit register file, indexed by halfword offset. */
   uint16_t regs[WII_DSP_SIZE / 2];
   /** True once the guest has asserted HALT. */
   bool halt_seen;
   /** True while DSPCSR HALT is set. */
   bool halted;
   /** The program the DSP is running. */
   wii_dsp_program program;
   /** ROM: the upload mail whose value comes next, or 0. */
   uint32_t rom_parameter;
   /** AX: the next mail is a command list address. */
   bool ax_next_is_list;
   /** AX: the command list's length, in 16-bit words. */
   unsigned ax_cmdlist_words;
   /** The uploaded microcode's Ector hash, or 0 if it was not read. */
   uint32_t ucode_crc;
   /** AX mixer state and the selected parameter-block layout. */
   wii_ax ax;
   /** The homebrew mixer, when one is running. */
   wii_dsp_mixer mixer;
   /** Mail for the CPU, oldest first; the first is in the mailbox once
    *  ready. */
   wii_dsp_mail mails[WII_DSP_MAILS];
   unsigned mail_count;
   /** Interrupt controller; not owned, may be NULL. */
   wii_irq *irq;
   /** The CPU's timebase; not owned, may be NULL (mail is then at once). */
   const uint64_t *tb;
   /** True while audio DMA runs. */
   bool audio_dma;
   /** Timebase at which the current audio DMA block ends. */
   uint64_t audio_block_end;
   /** AICR, for the DMA's sample rate; not owned, NULL means 32 kHz. */
   const uint32_t *ai_control;
   /** Where audio blocks go, or NULL. */
   wii_dsp_audio_fn audio_sink;
   void *audio_sink_ctx;
   /** ROM: the microcode upload's source address and length. */
   uint32_t rom_address;
   uint32_t rom_length;
   /** Guest address space for AX command lists; not owned, may be NULL. */
   wii_memory *memory;
} wii_dsp;

/** @brief Reset the register file. */
void
wii_dsp_init(wii_dsp *dsp);

/** @brief Attach the interrupt controller and the CPU's timebase. */
void
wii_dsp_attach(wii_dsp *dsp, wii_irq *irq, const uint64_t *tb);

/**
 * @brief Attach the guest address space AX command lists are read from.
 *
 * Without it the mailbox still answers the protocol, but command lists are
 * not executed.
 */
void
wii_dsp_attach_memory(wii_dsp *dsp, wii_memory *memory);

/** @brief Attach AICR (`&ai->control`), which holds the audio DMA's rate. */
void
wii_dsp_attach_ai(wii_dsp *dsp, const uint32_t *ai_control);

/** @brief Send the audio DMA's blocks to `sink`, or nowhere with NULL. */
void
wii_dsp_set_audio_sink(wii_dsp *dsp, wii_dsp_audio_fn sink, void *ctx);

/**
 * @brief When the DSP next interrupts the CPU by itself.
 *
 * @return The timebase of its next mail or audio block, or UINT64_MAX.
 */
uint64_t
wii_dsp_next_event(const wii_dsp *dsp);

/** @brief Deliver mail whose time has come; IOS calls it at safe points. */
void
wii_dsp_tick(wii_dsp *dsp);

/**
 * @brief MMIO hook for the DSP register window.
 *
 * Matches the `wii_mmio_fn` signature. Supports 16- and 32-bit accesses.
 */
bool
wii_dsp_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value);

#ifdef __cplusplus
}
#endif

/** @} */
