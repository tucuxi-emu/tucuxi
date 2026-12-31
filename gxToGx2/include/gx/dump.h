/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file dump.h
 * @brief The file of a frame dump: chunks, written one after the other.
 *
 * All numbers are big-endian. The file starts with "TUCUXIFD", the version
 * (#GX_DUMP_VERSION) and a zero. Each chunk is a header of #GX_DUMP_HEADER_SIZE
 * bytes and its data:
 *
 *     tag       four characters, below
 *     numbers   six words; what they mean depends on the tag
 *     packed    1 if the data is a zlib stream, else 0
 *     size      bytes of data once unpacked
 *     stored    bytes in the file
 *
 * A chunk needs nothing that comes after it, so a dump that was cut short is
 * good up to there. `tools/frame_dump.py` reads these files.
 *
 *     TEXT  lines of `word key=value ...`
 *     GXCM  the frame's GX commands (gx/command_log.h)
 *     GXRG  the registers before them (gx_command_log_registers())
 *     GXTM  the time of each draw and list: the five words of gx_command_time
 *     GXPK  the decoded frame (gx_frame_serialize())
 *     GLSL  a pixel shader's source; numbers: state
 *     TXTR  a texture, RGBA8; numbers: index, side, slot, -, width, height
 *     PICT  RGBA8 pixels; numbers: screen, step, x, y, width, height
 *     DPTH  depth, a float for each pixel; numbers as for PICT
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gx/draw.h"

#define GX_DUMP_VERSION 1u
/** Bytes before the first chunk. */
#define GX_DUMP_START_SIZE 16u
/** Bytes of a chunk before its data. */
#define GX_DUMP_HEADER_SIZE 40u

/** The numbers of a chunk. */
typedef struct gx_dump_numbers
{
   uint32_t n[6];
} gx_dump_numbers;

/** The side a TXTR chunk shows. */
enum
{
   GX_DUMP_TEXTURE_GUEST = 0, /**< Decoded from guest memory for the dump. */
   GX_DUMP_TEXTURE_HOST = 1,  /**< What the graphics chip samples. */
   GX_DUMP_TEXTURE_COPY = 2   /**< Made by a copy of the EFB; the index is the copy's. */
};

/** The screen a PICT or DPTH chunk shows. */
enum
{
   GX_DUMP_SCREEN_EFB = 0, /**< Drawn off the screen, for copies to textures. */
   GX_DUMP_SCREEN_GAMEPAD = 1,
   GX_DUMP_SCREEN_TV = 2,
   GX_DUMP_SCREEN_XFB = 3  /**< A program's own picture, drawn without GX. */
};

/** A part of a picture. */
typedef struct gx_dump_rect
{
   uint32_t x, y, width, height;
} gx_dump_rect;

/** A dump being written. */
typedef struct gx_dump
{
   /** Append to the file; false if that failed. */
   bool (*write)(void *user, const void *bytes, size_t size);
   /** Pack into `out` as a zlib stream; the size, or 0 if it does not fit in
    *  `room` bytes. NULL stores everything as it is. */
   size_t (*pack)(void *user, const void *bytes, size_t size, void *out, size_t room);
   void *user;
   uint8_t *scratch;     /**< For packed data, the caller's. */
   size_t scratch_size;
   uint64_t limit;       /**< Bytes the file may have; 0 for any number. */
   uint64_t written;     /**< Bytes it has. */
   uint32_t omitted;     /**< Chunks left out for the limit. */
   bool failed;          /**< A write failed; nothing is written any more. */
} gx_dump;

/** Write the start of the file. */
void
gx_dump_start(gx_dump *dump);

/**
 * Write a chunk.
 *
 * @param tag     Four characters.
 * @param numbers Its numbers, or NULL for zeros.
 * @return false if it was left out for the limit, or a write failed. TEXT is
 *         never left out.
 */
bool
gx_dump_chunk(gx_dump *dump, const char tag[4], const gx_dump_numbers *numbers,
              const void *bytes, size_t size);

/** Write a TEXT chunk. */
void
gx_dump_text(gx_dump *dump, const char *text);

/**
 * Compare two pictures of 32-bit pixels.
 *
 * @param pitch     Pixels from one line to the next, in both.
 * @param[out] rect The smallest rectangle with every difference; empty (all 0)
 *                  if there is none.
 * @return How many pixels differ.
 */
uint32_t
gx_dump_changed(const uint32_t *before, const uint32_t *after, uint32_t width,
                uint32_t height, uint32_t pitch, gx_dump_rect *rect);

/** Copy a part of a picture's lines to `out`, without the gaps. */
void
gx_dump_cut(const uint32_t *pixels, uint32_t pitch, const gx_dump_rect *rect, uint32_t *out);

/**
 * Describe how a state draws, as `key=value` words without a line end.
 *
 * @return The length, as snprintf().
 */
int
gx_dump_describe_state(const gx_draw_state *state, char *text, size_t size);

/** A primitive's name, such as `triangle_strip`. */
const char *
gx_dump_primitive_name(uint32_t primitive);
