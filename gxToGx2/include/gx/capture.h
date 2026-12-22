/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Capture of GX commands written through the write-gather pipe.
 *
 * The guest core appends every accepted pipe write to a fixed capture buffer
 * owned by the caller. A consumer later drains the buffer with a
 * ::gx_fifo_decoder; a partial command at the end is kept until the rest of
 * it arrives. No guest pointers are involved, so the captured bytes are an
 * immutable snapshot safe to hand to the renderer core.
 *
 * This module also provides the Broadway MMIO hook that feeds the capture
 * buffer and answers command processor register reads.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gx/fifo.h"

/** Write-gather pipe window: sixteen 32-bit slots. */
#define GX_PIPE_BASE 0xCC008000u
#define GX_PIPE_SIZE 0x40u

/** Command processor register block. */
#define GX_CP_BASE 0xCC000000u
#define GX_CP_SIZE 0x20u

/** Capture buffer backed by caller-owned memory. */
typedef struct gx_fifo_capture
{
   uint8_t *bytes;      /**< Caller-owned storage. */
   uint32_t capacity;  /**< Size of @ref bytes. */
   uint32_t length;    /**< Bytes currently held, including a partial command. */
   uint32_t write_count; /**< Pipe writes accepted since init or reset. */
   uint32_t lost_bytes;  /**< Bytes refused because the buffer was full. */
   uint32_t pipe_slot_mask; /**< Bit n set once pipe slot n has been written. */
   uint32_t wanted;      /**< Bytes the held command needs; a drain with fewer
                          *   does nothing. 0 when unknown. */
} gx_fifo_capture;

/**
 * Bind a capture buffer to caller-owned storage.
 *
 * @param capture  Capture state.
 * @param bytes    Storage of at least @p capacity bytes; not owned.
 * @param capacity Storage size in bytes.
 *
 * @return true on success, false on invalid arguments.
 */
bool
gx_fifo_capture_init(gx_fifo_capture *capture, uint8_t *bytes, uint32_t capacity);

/**
 * Discard captured bytes and overflow statistics.
 *
 * @param capture Capture state; NULL is ignored.
 */
void
gx_fifo_capture_reset(gx_fifo_capture *capture);

/**
 * Append an 8- or 16-bit pipe write to the capture.
 *
 * The pipe is a byte stream: libogc writes an opcode and register byte
 * before each value word, and the bytes simply follow the previous command's
 * bytes. This appends the value's low bytes, most significant first.
 *
 * @param capture Capture state.
 * @param value   Value written by the guest.
 * @param size    1 or 2.
 *
 * @return true if the bytes were stored, false if invalid or the buffer is full.
 */
bool
gx_fifo_capture_write_partial(gx_fifo_capture *capture, uint32_t value, unsigned size);

/**
 * Record one 32-bit pipe write.
 *
 * The value is stored big-endian, the order the hardware sees it. When the
 * buffer is full the write is refused and counted in lost_bytes rather than
 * overwriting captured commands: a dropped command would silently corrupt
 * every later one.
 *
 * @param capture Capture state.
 * @param value   Value written by the guest, host order.
 *
 * @return true if recorded, false if the buffer is full or arguments are bad.
 */
bool
gx_fifo_capture_write(gx_fifo_capture *capture, uint32_t value);

/**
 * Decode every complete command captured so far.
 *
 * Complete commands are reported through the decoder's callbacks and then
 * removed from the buffer. An incomplete command at the end is moved to the
 * front and kept for the next drain; a primitive is not looked at again until
 * all of its vertices have arrived. A run that stops on an error (an
 * undefined VAT or a callback) stops at that command; the bytes decoded so
 * are consumed so the consumer can report the fault and reset.
 *
 * @param capture Capture state.
 * @param decoder Decoder whose callbacks receive the commands.
 *
 * @return A #gx_fifo_status for the decoded run; GX_FIFO_INVALID_ARGUMENT
 *         if capture or decoder is NULL.
 */
gx_fifo_status
gx_fifo_capture_drain(gx_fifo_capture *capture, gx_fifo_decoder *decoder);

/** Counts of captured commands by opcode class. */
typedef struct gx_trace
{
   uint32_t cp;        /**< CP register loads (0x08). */
   uint32_t xf;        /**< XF register loads (0x10). */
   uint32_t indexed;   /**< Indexed XF loads (0x20-0x38). */
   uint32_t bp;        /**< BP register loads (0x61). */
   uint32_t primitives; /**< Draw commands (0x80-0xbf). */
   uint32_t vertices;  /**< Vertices in those draw commands. */
   uint32_t lists;     /**< Display-list calls (0x40); bytes are not captured. */
   uint32_t misc;      /**< Metrics and cache invalidates. */
   uint32_t unknown;   /**< Opcodes outside the known classes. */
   /** Writes of BP register 0x45 (draw done/token), one per GX_SetDrawDone. */
   uint32_t draw_done;
} gx_trace;

/**
 * Build a decoder that counts commands into a ::gx_trace. The count of
 * draw-done writes lets a device model raise the pixel engine finish
 * interrupt that GX_DrawDone waits for.
 *
 * @param trace   Counts, zeroed by this call.
 * @param decoder Decoder to initialize with the counting callbacks.
 *
 * @return true on success, false on invalid arguments.
 */
bool
gx_trace_init(gx_trace *trace, gx_fifo_decoder *decoder);


/**
 * Broadway MMIO hook: write-gather pipe writes and CP register reads.
 *
 * Matches the parent repository's MMIO hook signature. Pipe writes of 1, 2
 * or 4 bytes append their bytes at any pipe address, as the hardware does.
 * Reads of
 * the pipe and any access outside the two GX blocks are refused so the access
 * faults or falls through to the caller's policy.
 *
 * @note CP reads report an empty, never-full FIFO. Real command processor
 *       pointer and status behaviour is not modelled yet.
 *
 * @param ctx      Pointer to ::gx_fifo_capture.
 * @param address  Guest address.
 * @param size     Access size in bytes.
 * @param write    True for a write.
 * @param value    Value to read or write.
 *
 * @return true if the access was handled, false otherwise.
 */
bool
gx_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value);
