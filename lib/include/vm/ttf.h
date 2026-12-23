/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file ttf.h
 * @brief A TrueType font as a vm_font (vm/font.h), drawn with FreeType.
 *
 * Characters are drawn into the glyph texture the first time they are needed
 * at a size, and stay there. A full texture is emptied at the next
 * vm_ttf_begin_frame(), between two frames, so a glyph is never replaced
 * while the GPU may still read it.
 *
 * Portable: on the Wii U the font data is the system's shared font
 * (OSGetSharedData) and the texture memory comes from vm/canvas_gx2.h; the
 * menu preview uses a font file and plain memory.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "vm/font.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Glyph pictures kept at once (a power of two). */
#define VM_TTF_GLYPHS 2048u
/** @brief Character widths kept at once (a power of two). */
#define VM_TTF_ADVANCES 512u

/** @brief A glyph picture that was drawn; `pixels` is 0 for a free entry. */
typedef struct vm_ttf_glyph
{
   uint32_t code;   /**< Unicode character. */
   uint16_t pixels; /**< Size it was drawn at. */
   bool bold;       /**< Drawn heavier. */
   bool drawn;      /**< false: the font could not give one. */
   vm_glyph glyph;  /**< What vm_font.glyph gives. */
} vm_ttf_glyph;

/** @brief A font and its glyph texture. Large: give it static storage. */
typedef struct vm_ttf
{
   vm_font font;                       /**< First, so a vm_font pointer is a vm_ttf pointer. */
   void *library;                      /**< FT_Library. */
   void *face;                         /**< FT_Face. */
   uint8_t *texels;                    /**< Caller's 8-bit coverage texture. */
   uint32_t width;                     /**< Of the texture. */
   uint32_t height;                    /**< Of the texture. */
   uint32_t pitch;                     /**< Bytes from one row to the next. */
   uint32_t row_x;                     /**< Where the next glyph goes. */
   uint32_t row_y;                     /**< Top of the current row. */
   uint32_t row_height;                /**< Tallest glyph in it. */
   bool full;                          /**< No room was left: empty it next frame. */
   bool changed;                       /**< Texels written since the caller last cleared this. */
   uint32_t glyph_count;               /**< Entries in use. */
   vm_ttf_glyph glyphs[VM_TTF_GLYPHS]; /**< Hash table by code, size and weight. */
   struct
   {
      uint32_t code; /**< 0 for a free entry. */
      float advance; /**< See vm_font.advance. */
   } advances[VM_TTF_ADVANCES]; /**< Widths, one place per code. */
} vm_ttf;

/**
 * @brief Open a font.
 *
 * @param ttf     Receives the font.
 * @param data    The font file in memory; must stay there until
 *                vm_ttf_free().
 * @param size    Its bytes.
 * @param texels  Glyph texture, one byte of coverage per texel.
 * @param width   Its width in texels.
 * @param height  Its height in texels.
 * @param pitch   Bytes from one row to the next.
 *
 * @return false if FreeType cannot use the data; nothing is then held.
 */
bool
vm_ttf_init(vm_ttf *ttf, const void *data, size_t size, uint8_t *texels, uint32_t width,
            uint32_t height, uint32_t pitch);

/** @brief Call before describing a frame's canvases, when no draw that reads
 *         the glyph texture is under way. */
void
vm_ttf_begin_frame(vm_ttf *ttf);

/** @brief Close the font. The texture and the font data stay the caller's. */
void
vm_ttf_free(vm_ttf *ttf);

#ifdef __cplusplus
}
#endif
