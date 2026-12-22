/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief The guest-visible GX device: command capture, pixel engine
 *        interrupts and frame collection.
 *
 * `wii_gpu` ties the gxToGx2 pieces to the VM. It takes the guest's
 * write-gather pipe writes, decodes them (following display lists into guest
 * memory), builds clip-space frames for a GX2 renderer, and models the pixel
 * engine (PE) interrupts libogc and games wait on:
 *
 * - draw done (BP 0x45 bit 1) raises PE finish, PI cause bit 10;
 * - a draw sync token (BP 0x48) latches the token and raises PE token, PI
 *   cause bit 9;
 * - writing bit 3 or bit 2 of the PE interrupt status register acknowledges
 *   finish or token and drops the PI cause.
 *
 * Indexed vertex attributes are resolved from the CP arrays in guest RAM, and
 * every BP load also updates the builder's BP shadow (`builder.bp`), which
 * holds the texture, TEV and blend state of the current draw.
 *
 * A frame ends at a copy to the external framebuffer (BP 0x52 with the
 * copy-to-XFB bit) or at draw done, whichever comes first; boundaries with no
 * draws do not produce empty frames.
 *
 * Only built together with gxToGx2 (WII_HAVE_GXTOGX2).
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gx/capture.h"
#include "gx/draw.h"
#include "wii/irq.h"
#include "wii/memory.h"
#include "wii/pipe.h"

/** PI cause bit for the pixel engine token interrupt. */
#define WII_GPU_PI_PE_TOKEN (1u << 9)
/** PI cause bit for the pixel engine finish interrupt. */
#define WII_GPU_PI_PE_FINISH (1u << 10)

/** Pixel engine register block. */
#define WII_PE_BASE 0xCC001000u
#define WII_PE_SIZE 0x100u
/** PE interrupt status/control: 0 token enable, 1 finish enable,
 *  2 token pending, 3 finish pending (write 1 to acknowledge). */
#define WII_PE_INTERRUPT_STATUS 0xCC00100Au
/** PE draw sync token (16 bits). */
#define WII_PE_TOKEN 0xCC00100Eu

typedef struct wii_gpu
{
   wii_memory *memory;   /**< Guest memory, for display lists. */
   wii_irq *irq;         /**< PI interrupt controller. */
   gx_fifo_capture capture;
   wii_pipe pipe;        /**< ::capture as the direct pipe path sees it. */
   gx_fifo_decoder decoder;
   gx_frame_builder builder;
   gx_trace counts;      /**< Command counts since init. */
   gx_frame *frames;     /**< Two caller-provided frames: building, completed. */
   unsigned building;    /**< Index of the frame being built. */
   bool frame_ready;     /**< The completed frame has not been taken yet. */
   uint32_t frames_completed;
   uint32_t lists_missing; /**< Display lists outside guest memory. */
   uint16_t pe_control;  /**< PE interrupt enables (bits 0-1). */
   uint16_t pe_pending;  /**< PE pending interrupts (bits 2-3). */
   uint16_t pe_token;    /**< Last draw sync token. */
   /** The palette half of TMEM: TLUT loads copy guest palettes here, and
    *  colour-indexed textures read them (gx_frame_builder_decode_texture()). */
   uint8_t tmem[GX_TMEM_TLUT_SIZE];
} wii_gpu;

/**
 * Initialize the device.
 *
 * @param gpu              Device state.
 * @param memory           Guest memory (display lists are read from it).
 * @param irq              PI interrupt controller.
 * @param capture_buffer   Storage for undecoded pipe bytes.
 * @param capture_capacity Size of @p capture_buffer.
 * @param frames           Two frames: one being built, one completed.
 *
 * @return false for NULL arguments.
 */
bool
wii_gpu_init(wii_gpu *gpu, wii_memory *memory, wii_irq *irq,
             uint8_t *capture_buffer, uint32_t capture_capacity, gx_frame frames[2]);

/**
 * Let pipe writes append to the capture directly (wii/pipe.h), skipping MMIO
 * dispatch. Call it where wii_gpu_mmio() is attached as the Broadway hook;
 * the result of every write is the same.
 *
 * @param gpu Initialized device; it must outlive its guest memory's use.
 */
void
wii_gpu_attach_pipe(wii_gpu *gpu);

/**
 * Broadway MMIO hook for the write-gather pipe, the command processor and the
 * pixel engine. Matches ::wii_mmio_fn; returns false for other addresses.
 */
bool
wii_gpu_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value);

/**
 * Decode everything captured so far and deliver the resulting interrupts.
 * Call it regularly from the VM tick.
 *
 * @return The decode status of this drain.
 */
gx_fifo_status
wii_gpu_service(wii_gpu *gpu);

/**
 * Take the most recently completed frame, if there is one not taken yet.
 * The frame stays valid until the next frame completes.
 */
const gx_frame *
wii_gpu_take_frame(wii_gpu *gpu);

/** The most recently completed frame, taken or not; NULL before the first. */
const gx_frame *
wii_gpu_last_frame(const wii_gpu *gpu);

/** The frame still being built (draws since the last boundary). */
const gx_frame *
wii_gpu_pending_frame(const wii_gpu *gpu);
