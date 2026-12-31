/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file command_log.h
 * @brief The GX commands of one frame, with the time each draw took to decode.
 *
 * For a frame dump (gx/dump.h). The log is written from the decoder's
 * callbacks, so it starts and ends exactly with the frame, and it can be
 * decoded again without guest memory: the commands of a display list are where
 * the list was called, and an indexed XF load is written as a direct one. The
 * registers are kept as they were before the first command. Vertices are as
 * the guest sent them, so those with indices still need its arrays.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gx/bp_state.h"
#include "gx/cp_state.h"
#include "gx/fifo.h"
#include "gx/xf_state.h"

/** What a ::gx_command_time is about. */
enum
{
   GX_COMMAND_PRIMITIVE = 0,
   GX_COMMAND_LIST = 1
};

/** The draw of a primitive that was dropped. */
#define GX_COMMAND_NO_DRAW 0xFFFFFFFFu

/** The time one command took. */
typedef struct gx_command_time
{
   uint32_t kind;   /**< #GX_COMMAND_PRIMITIVE or #GX_COMMAND_LIST. */
   uint32_t offset; /**< Where it, or the list's first command, is in the log. */
   uint32_t what;   /**< Draw of the frame it went into, or the list's address. */
   uint32_t size;   /**< Vertices, or the list's bytes. */
   uint32_t ticks;  /**< Time in ticks of the caller's clock. */
} gx_command_time;

/** The commands of one frame. */
typedef struct gx_command_log
{
   uint8_t *bytes;     /**< Storage, the caller's. */
   uint32_t capacity;
   uint32_t length;    /**< Bytes used. */
   uint32_t lost;      /**< Bytes without room; the log then ends too early. */
   gx_command_time *times; /**< Storage, the caller's. */
   uint32_t times_capacity;
   uint32_t time_count;
   uint32_t times_lost;
   bool whole;         /**< It has the frame from its first command. */
   uint64_t started;   /**< The caller's clock at the start and the end. */
   uint64_t ended;
   gx_cp_state cp;     /**< Registers before the first command. */
   gx_bp_state bp;
   gx_xf_state xf;
} gx_command_log;

/** Bytes gx_command_log_registers() writes. */
#define GX_COMMAND_LOG_REGISTER_BYTES                                                         \
   (4u * (4u + 3u * GX_VAT_COUNT + 2u * GX_CP_ARRAY_COUNT + GX_BP_REGISTER_COUNT +            \
          GX_XF_MATRIX_WORDS + GX_XF_POST_MATRIX_WORDS + GX_XF_NORMAL_MATRIX_WORDS +          \
          GX_XF_LIGHT_WORDS + GX_XF_REGISTER_COUNT))

/** Set a log up on the caller's storage; it is empty and not whole. */
void
gx_command_log_init(gx_command_log *log, uint8_t *bytes, uint32_t capacity,
                    gx_command_time *times, uint32_t times_capacity);

/** Empty the log and begin a frame, with the registers as they are now. */
void
gx_command_log_start(gx_command_log *log, const gx_cp_state *cp, const gx_bp_state *bp,
                     const gx_xf_state *xf, uint64_t now);

void
gx_command_log_cp(gx_command_log *log, uint8_t command, uint32_t value);

void
gx_command_log_bp(gx_command_log *log, uint8_t command, uint32_t value);

/** A load of 1 to 16 big-endian words. */
void
gx_command_log_xf(gx_command_log *log, uint16_t address, const uint8_t *values, unsigned words);

/** A primitive with its vertices as the guest sent them. */
void
gx_command_log_primitive(gx_command_log *log, const gx_primitive_command *command,
                         const uint8_t *vertices);

void
gx_command_log_time(gx_command_log *log, const gx_command_time *time);

/**
 * Add the log of a later frame that was joined to this one (gx_frame_append()).
 *
 * @param draws Draws the earlier frame had before the other was added.
 */
void
gx_command_log_append(gx_command_log *log, const gx_command_log *later, uint32_t draws);

/**
 * Write the registers as big-endian words: MATINDEX_A and _B, VCD_LO and _HI,
 * the three VAT words of each format, the array bases, the array strides, the
 * 256 BP registers, and XF's matrices, post matrices, normal matrices, lights
 * and registers.
 */
void
gx_command_log_registers(const gx_command_log *log, uint8_t out[GX_COMMAND_LOG_REGISTER_BYTES]);
