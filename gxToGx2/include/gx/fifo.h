/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Decoder for GX FIFO and display-list command byte streams.
 *
 * The decoder walks a big-endian GX command stream, maintains the CP state
 * needed to size primitive commands, and reports each command through
 * callbacks. It never reads guest memory itself: a display list is reported
 * to the caller, which fetches the bytes from a snapshot and feeds them back
 * through gx_fifo_decode().
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gx/cp_state.h"
#include "gx/vertex.h"

struct gx_fifo_decoder;

/** GX primitive types, encoded in bits 6-3 of the primitive command byte. */
typedef enum gx_primitive {
   GX_PRIMITIVE_QUADS = 0,
   GX_PRIMITIVE_QUADS_2,     /**< Non-standard quad encoding. */
   GX_PRIMITIVE_TRIANGLES,
   GX_PRIMITIVE_TRIANGLE_STRIP,
   GX_PRIMITIVE_TRIANGLE_FAN,
   GX_PRIMITIVE_LINES,
   GX_PRIMITIVE_LINE_STRIP,
   GX_PRIMITIVE_POINTS
} gx_primitive;

/** CP array targeted by an indexed XF load (0x20, 0x28, 0x30, 0x38). */
typedef enum gx_indexed_array {
   GX_INDEXED_XF_A = 12, /**< Usually position matrices. */
   GX_INDEXED_XF_B = 13, /**< Usually normal matrices. */
   GX_INDEXED_XF_C = 14, /**< Usually texture matrices. */
   GX_INDEXED_XF_D = 15  /**< Usually light objects. */
} gx_indexed_array;

/** Outcome of a decode run. */
typedef enum gx_fifo_status {
   GX_FIFO_OK = 0,           /**< Every command was decoded. */
   GX_FIFO_TRUNCATED,        /**< The stream ended inside a command. */
   GX_FIFO_BAD_VERTEX_SIZE,  /**< A primitive used a VAT with no valid size. */
   GX_FIFO_LIST_DEPTH,       /**< The display-list recursion limit was hit. */
   GX_FIFO_BUDGET,           /**< The per-run command budget was exhausted. */
   GX_FIFO_STOPPED,          /**< A callback asked to stop decoding. */
   GX_FIFO_INVALID_ARGUMENT  /**< A NULL decoder or stream was passed. */
} gx_fifo_status;

/** One primitive draw command, reported before its vertex bytes. */
typedef struct gx_primitive_command {
   uint8_t primitive;   /**< #gx_primitive. */
   uint8_t vat;        /**< Vertex attribute table used by the vertex bytes. */
   uint16_t count;     /**< Number of vertices that follow. */
   uint32_t vertex_size; /**< Bytes per vertex in this command. */
   /** The vertices' layout, valid during the callback; NULL if not known. */
   const gx_vertex_format *format;
} gx_primitive_command;

/** Result a display-list callback returns. */
typedef enum gx_list_action {
   GX_LIST_CONTINUE = 0, /**< Keep decoding the calling stream. */
   GX_LIST_STOP          /**< Stop decoding the calling stream. */
} gx_list_action;

/**
 * Command sink. Every member is optional; NULL callbacks are skipped.
 */
typedef struct gx_fifo_callbacks {
   void *user; /**< Passed back to every callback. */
   /** CP register load (0x08). */
   void (*on_cp)(void *user, uint8_t command, uint32_t value);
   /** XF register load (0x10). */
   void (*on_xf)(void *user,
                 uint16_t address,
                 const uint8_t *values,
                 unsigned count); /**< Raw big-endian words. */
   /** Indexed XF load (0x20-0x38); index selects the array entry. */
   void (*on_indexed_xf)(void *user,
                         gx_indexed_array array,
                         uint32_t index,
                         uint16_t address,
                         unsigned count);
   /** BP register load (0x61). */
   void (*on_bp)(void *user, uint8_t command, uint32_t value);
   /** Draw command; vertices are raw big-endian bytes. */
   void (*on_primitive)(void *user,
                        const gx_primitive_command *command,
                        const uint8_t *vertices);
   /**
    * Called for 0x40; the caller decodes the list bytes with
    * gx_fifo_decode_list() using the decoder passed here. As on hardware,
    * the address and size are rounded down to 32-byte multiples.
    */
   gx_list_action (*on_display_list)(void *user,
                                     struct gx_fifo_decoder *decoder,
                                     uint32_t address,
                                     uint32_t size);
   /** Called for the one-byte 0x44 (metrics) and 0x48 (vertex cache invalidate). */
   void (*on_misc)(void *user, uint8_t opcode);
   /** Called for any other opcode; decoding continues one byte later. */
   void (*on_unknown)(void *user, uint8_t opcode);
} gx_fifo_callbacks;

/** Maximum display-list nesting depth. */
#define GX_FIFO_MAX_LIST_DEPTH 16

/** Streaming decoder state. */
struct gx_fifo_decoder {
   gx_cp_state cp; /**< CP state shadow, updated by CP commands. */
   gx_fifo_callbacks callbacks; /**< Command sink supplied at init. */
   unsigned list_depth;   /**< Current display-list nesting depth. */
   uint32_t command_count; /**< Commands decoded since the last reset. */
   uint32_t max_commands;  /**< Per-run budget; 0 means unlimited. */
   /** Length of the primitive the last run stopped short of, counted from its
    *  opcode; 0 when it stopped for anything else. A streaming consumer need
    *  not try again before it holds that many bytes. */
   uint32_t wanted;
   gx_vertex_format formats[GX_VAT_COUNT]; /**< Each VAT's layout, when last used. */
};

/** @see gx_fifo_decoder (declared above as an incomplete type). */
typedef struct gx_fifo_decoder gx_fifo_decoder;

/**
 * Prepare a decoder with zeroed CP state and no command budget.
 *
 * @param decoder   Decoder to initialize.
 * @param callbacks Callbacks to store; members may be NULL.
 *
 * @return true on success, false if @p decoder is NULL.
 */
bool
gx_fifo_decoder_init(gx_fifo_decoder *decoder, const gx_fifo_callbacks *callbacks);

/**
 * Decode a run of big-endian GX command bytes.
 *
 * Decoding stops at the end of the stream, on a truncated command, when the
 * command budget (max_commands, if set) runs out, or when a display-list
 * callback returns #GX_LIST_STOP. CP commands update the decoder's CP state
 * before the callback runs, so primitive commands are always sized against
 * current state.
 *
 * @param decoder Decoder created by gx_fifo_decoder_init().
 * @param bytes   Command bytes; may be a display list or FIFO snapshot.
 * @param length  Number of bytes available.
 *
 * @return A #gx_fifo_status describing how the run ended.
 */
gx_fifo_status
gx_fifo_decode(gx_fifo_decoder *decoder, const uint8_t *bytes, uint32_t length);

/**
 * Decode a run of command bytes and report how many were consumed.
 *
 * Behaves like gx_fifo_decode() but also tells a streaming consumer where
 * to resume: @p consumed is the number of bytes fully accounted for, which
 * is where decoding stopped on error and the whole stream on success. Bytes
 * after @p consumed are an incomplete or undecodable command.
 *
 * @param decoder        Decoder created by gx_fifo_decoder_init().
 * @param bytes          Command bytes.
 * @param length         Number of bytes available.
 * @param[out] consumed Receives the number of bytes accounted for.
 *
 * @return A #gx_fifo_status describing how the run ended.
 */
gx_fifo_status
gx_fifo_decode_run(gx_fifo_decoder *decoder,
                                  const uint8_t *bytes,
                                  uint32_t length,
                                  uint32_t *consumed);

/**
 * Nest into a display list. Call from on_display_list, which receives the
 * decoder to pass here.
 *
 * Entering more than #GX_FIFO_MAX_LIST_DEPTH lists deep is refused with
 * #GX_FIFO_LIST_DEPTH so malformed guest data cannot recurse without bound.
 * The depth is restored on return even if the nested decode fails.
 *
 * @param decoder Decoder currently running.
 * @param bytes   Display-list bytes from an immutable snapshot.
 * @param length  Number of bytes.
 *
 * @return A #gx_fifo_status for the nested run; #GX_FIFO_LIST_DEPTH if the
 *         decoder is already at maximum depth.
 */
gx_fifo_status
gx_fifo_decode_list(gx_fifo_decoder *decoder, const uint8_t *bytes, uint32_t length);
