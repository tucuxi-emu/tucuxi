/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file font.h
 * @brief Text measuring and glyph images for vm/canvas.h.
 *
 * vm_font is what the canvas needs of a font: how far each character moves
 * the pen, and where its picture is in the glyph texture. The tests give
 * their own; vm_ttf (vm/ttf.h) reads a TrueType font.
 *
 * Widths come from the font's own units, not from the pixels of one size, so
 * a text is cut and wrapped at the same place on the TV and on the GamePad.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Size (em height, in the canvas's units) and weight of a text. */
typedef struct vm_text_style
{
   float size; /**< Em height in units. */
   bool bold;  /**< Draw heavier; widths stay the same. */
} vm_text_style;

/** @brief One character's picture. */
typedef struct vm_glyph
{
   float uv[4];  /**< Left, top, right, bottom in the glyph texture, 0 to 1. */
   float left;   /**< From the pen to the picture's left edge, in pixels. */
   float top;    /**< From the baseline up to its top edge, in pixels. */
   float width;  /**< In pixels; 0 for a blank such as a space. */
   float height; /**< In pixels. */
} vm_glyph;

/** @brief A font, as the canvas sees it. */
typedef struct vm_font
{
   /** Pen movement for a character, as a fraction of the text size. */
   float (*advance)(struct vm_font *font, uint32_t code);
   /** Picture of a character @p pixels high; false when there is none. */
   bool (*glyph)(struct vm_font *font, uint32_t code, uint32_t pixels, bool bold,
                 vm_glyph *glyph);
   /** A texel of full coverage in the glyph texture, for plain shapes. */
   float white_u;
   float white_v; /**< The same, downwards. */
} vm_font;

/** @brief A line of a wrapped text: a part of the original string. */
typedef struct vm_text_line
{
   uint32_t start;  /**< First byte. */
   uint32_t length; /**< Bytes, without the spaces the line broke at. */
} vm_text_line;

/**
 * @brief Read one character of UTF-8 and step past it.
 *
 * Damaged or cut sequences are skipped one byte at a time.
 *
 * @param text    The text.
 * @param length  Its bytes; reading stops there or at a NUL.
 * @param at      Position, moved past what was read.
 *
 * @return The character, or 0 at the end.
 */
uint32_t
vm_utf8_next(const char *text, size_t length, size_t *at);

/** @brief Width of a text (up to @p length bytes) in units. */
float
vm_text_width(vm_font *font, vm_text_style style, const char *text, size_t length);

/**
 * @brief Break a text into lines no wider than @p width.
 *
 * Lines break at spaces and at the text's own line breaks. A word wider than
 * the line is broken inside, and text without spaces (Japanese) breaks
 * anywhere.
 *
 * @param font   Font to measure with.
 * @param style  Its size.
 * @param text   UTF-8 text.
 * @param width  Widest line, in units.
 * @param lines  Receives the lines.
 * @param max    Room in @p lines; text past it is left out.
 *
 * @return Number of lines.
 */
uint32_t
vm_text_wrap(vm_font *font, vm_text_style style, const char *text, float width,
             vm_text_line *lines, uint32_t max);

#ifdef __cplusplus
}
#endif
