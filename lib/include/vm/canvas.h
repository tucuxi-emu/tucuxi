/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file canvas.h
 * @brief A list of 2D shapes, images and text to draw, for menus.
 *
 * A program describes a picture in its own units (say 1280x720); the canvas
 * turns it into triangles in target pixels, so the same drawing code serves a
 * 1080p TV and the 854x480 GamePad with sharp text on both. Edges are
 * smoothed by a strip of one pixel that fades out, which needs neither
 * multisampling nor a special shader.
 *
 * This part is portable and calls no Wii U function: vm/canvas_gx2.h draws a
 * canvas with GX2, and the host tests and the menu preview draw it in
 * software. Every vertex samples one of two textures and multiplies it by its
 * colour; plain shapes sample a white texel of the glyph texture, so shapes
 * and text share draws.
 *
 * Nothing is allocated: the caller gives the vertex memory. When it is full,
 * further shapes are left out and counted in `dropped`.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "vm/font.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Most draws in one canvas; a new one starts when the texture or the
 *         clip rectangle changes. */
#define VM_CANVAS_MAX_BATCHES 64u

/** @brief Straight (not premultiplied) colour, components 0 to 1. */
typedef struct vm_color
{
   float r; /**< Red. */
   float g; /**< Green. */
   float b; /**< Blue. */
   float a; /**< Opacity. */
} vm_color;

/** @brief A rectangle in the caller's units. */
typedef struct vm_area
{
   float x;      /**< Left edge. */
   float y;      /**< Top edge. */
   float width;  /**< To the right edge. */
   float height; /**< To the bottom edge. */
} vm_area;

/** @brief One vertex: target pixels, texture coordinates 0 to 1, colour. */
typedef struct vm_canvas_vertex
{
   float x;        /**< Target pixels from the left. */
   float y;        /**< Target pixels from the top. */
   float u;        /**< Across the texture, 0 to 1. */
   float v;        /**< Down the texture, 0 to 1. */
   vm_color color; /**< Multiplies the texture. */
} vm_canvas_vertex;

/** @brief Which texture a draw samples. */
typedef enum vm_canvas_source
{
   VM_CANVAS_GLYPHS = 0, /**< Coverage (white with alpha), see vm/font.h. */
   VM_CANVAS_IMAGES = 1  /**< The caller's RGBA images. */
} vm_canvas_source;

/** @brief Triangles that share a texture and a clip rectangle. */
typedef struct vm_canvas_batch
{
   vm_canvas_source source; /**< Texture they sample. */
   uint32_t clip_x;         /**< Clip rectangle, in target pixels. */
   uint32_t clip_y;         /**< Its top. */
   uint32_t clip_width;     /**< Its width. */
   uint32_t clip_height;    /**< Its height. */
   uint32_t first;          /**< First vertex. */
   uint32_t count;          /**< Vertices, three per triangle. */
} vm_canvas_batch;

/** @brief A picture being described. */
typedef struct vm_canvas
{
   vm_canvas_vertex *vertices;                     /**< Caller's memory. */
   uint32_t capacity;                              /**< Vertices that fit. */
   uint32_t used;                                  /**< Vertices described so far. */
   uint32_t dropped;                               /**< Vertices that did not fit. */
   vm_canvas_batch batches[VM_CANVAS_MAX_BATCHES]; /**< Draws, in order. */
   uint32_t batch_count;                           /**< Draws so far. */
   vm_font *font;                                  /**< For text and the white texel. */
   uint32_t width;                                 /**< Target size in pixels. */
   uint32_t height;                                /**< Target height in pixels. */
   float scale_x;                                  /**< Pixels per caller's unit. */
   float scale_y;                                  /**< The same, downwards. */
   uint32_t clip[4];                               /**< Current clip: x, y, width, height. */
   float alpha;                                    /**< Multiplies every colour's alpha. */
} vm_canvas;

/** @brief How a line of text sits on its x coordinate. */
typedef enum vm_text_align
{
   VM_TEXT_LEFT = 0,
   VM_TEXT_CENTER,
   VM_TEXT_RIGHT
} vm_text_align;

/** @brief A colour from 0xRRGGBB and an alpha. */
vm_color
vm_color_hex(uint32_t rgb, float alpha);

/** @brief The colour @p t (0 to 1) of the way from @p a to @p b. */
vm_color
vm_color_mix(vm_color a, vm_color b, float t);

/**
 * @brief Give a canvas its vertex memory.
 *
 * @param canvas    The canvas.
 * @param vertices  Room for @p capacity vertices; the caller keeps it.
 * @param capacity  Vertices in @p vertices.
 */
void
vm_canvas_init(vm_canvas *canvas, vm_canvas_vertex *vertices, uint32_t capacity);

/**
 * @brief Start a new picture.
 *
 * @param canvas       The canvas.
 * @param font         Font for text and the texture of plain shapes.
 * @param width        Target width in pixels.
 * @param height       Target height in pixels.
 * @param unit_width   Width of the picture in the caller's units.
 * @param unit_height  Height of the picture in the caller's units.
 */
void
vm_canvas_begin(vm_canvas *canvas, vm_font *font, uint32_t width, uint32_t height,
                float unit_width, float unit_height);

/** @brief Draw only inside @p area from now on; NULL ends clipping. */
void
vm_canvas_clip(vm_canvas *canvas, const vm_area *area);

/** @brief A rectangle with a colour at each corner, edges not smoothed. */
void
vm_canvas_rect(vm_canvas *canvas, const vm_area *area, vm_color top_left, vm_color top_right,
               vm_color bottom_left, vm_color bottom_right);

/**
 * @brief A quadrilateral with a colour at each corner, edges not smoothed.
 *
 * @param canvas  The canvas.
 * @param points  x, y of the four corners in order around the shape.
 * @param colors  Their colours.
 */
void
vm_canvas_quad(vm_canvas *canvas, const float points[8], const vm_color colors[4]);

/**
 * @brief A rounded rectangle with a vertical gradient.
 *
 * @param canvas  The canvas.
 * @param area    Its bounds.
 * @param radius  Corner radius; half the height makes a pill.
 * @param soften  Width over which the edge fades, in units; 0 for a sharp,
 *                smoothed edge. Large values make a shadow or a glow.
 * @param top     Colour at the top.
 * @param bottom  Colour at the bottom.
 */
void
vm_canvas_round_rect(vm_canvas *canvas, const vm_area *area, float radius, float soften,
                     vm_color top, vm_color bottom);

/** @brief The outline of a rounded rectangle, @p thickness inside its bounds. */
void
vm_canvas_round_frame(vm_canvas *canvas, const vm_area *area, float radius, float thickness,
                      vm_color color);

/** @brief A disc, coloured from its centre to its edge. */
void
vm_canvas_disc(vm_canvas *canvas, float x, float y, float radius, vm_color center,
               vm_color edge);

/** @brief A circle's outline, @p thickness inside @p radius. */
void
vm_canvas_ring(vm_canvas *canvas, float x, float y, float radius, float thickness,
               vm_color color);

/**
 * @brief Draw part of the image texture.
 *
 * @param canvas  The canvas.
 * @param area    Where to draw it.
 * @param uv      Part of the texture: left, top, right, bottom, 0 to 1.
 * @param tint    Multiplies the image; white leaves it as it is.
 */
void
vm_canvas_image(vm_canvas *canvas, const vm_area *area, const float uv[4], vm_color tint);

/**
 * @brief Draw @p length bytes of UTF-8 as one line.
 *
 * @param canvas    The canvas.
 * @param x         Left, middle or right of the line, by @p align.
 * @param baseline  Height of the baseline.
 * @param style     Size (in units) and weight.
 * @param align     What @p x means.
 * @param color     Text colour.
 * @param text      UTF-8; bytes that are not are skipped.
 * @param length    Bytes to draw; SIZE_MAX for all.
 */
void
vm_canvas_text(vm_canvas *canvas, float x, float baseline, vm_text_style style,
               vm_text_align align, vm_color color, const char *text, size_t length);

/**
 * @brief Draw a line of text cut with "..." where it would be wider than
 *        @p max_width. Same arguments as vm_canvas_text() otherwise.
 *
 * @return Width drawn, in units.
 */
float
vm_canvas_text_fit(vm_canvas *canvas, float x, float baseline, vm_text_style style,
                   vm_text_align align, vm_color color, const char *text, float max_width);

#ifdef __cplusplus
}
#endif
