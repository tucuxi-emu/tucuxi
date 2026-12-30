/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file canvas_gx2.h
 * @brief Draw canvases (vm/canvas.h) with GX2.
 *
 * One shader pair draws everything: a texture times the vertex colour. It is
 * compiled once with CafeGLSL in vm_canvas_gx2_init(), like the guest's TEV
 * shaders (ADR 0004); nothing is compiled or allocated while drawing.
 *
 * The two textures are plain memory the caller writes: the glyphs (8-bit
 * coverage, for vm/ttf.h) and the images (RGBA). Set `changed` after writing
 * one. Write them, and describe canvases, only when the GPU is idle, as it is
 * after WHBGfxFinishRender().
 *
 * Everything lives in MEM2, so it outlasts the HOME Menu, which takes MEM1.
 * All calls belong to the thread that owns GX2.
 *
 * Part of `tucuxi_ui`.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <gx2/sampler.h>
#include <gx2/shaders.h>
#include <gx2/surface.h>
#include <gx2/texture.h>

#include "vm/canvas.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A texture the CPU writes. */
typedef struct vm_canvas_texture
{
   uint8_t *pixels;    /**< First row. */
   uint32_t width;     /**< In texels. */
   uint32_t height;    /**< In texels. */
   uint32_t pitch;     /**< Bytes from one row to the next. */
   bool changed;       /**< Set by the writer, cleared by the next draw. */
   GX2Texture texture; /**< For the GPU. */
} vm_canvas_texture;

/** @brief The shader, textures and sampler that draw canvases. */
typedef struct vm_canvas_gx2
{
   GX2VertexShader *vertex;   /**< From CafeGLSL. */
   GX2PixelShader *pixel;     /**< From CafeGLSL. */
   GX2FetchShader fetch;      /**< Reads a vm_canvas_vertex. */
   void *fetch_program;       /**< Its program. */
   uint32_t sampler_location; /**< Of the pixel shader's texture. */
   GX2Sampler sampler;        /**< Linear, clamped. */
   vm_canvas_texture glyphs;  /**< Texture of VM_CANVAS_GLYPHS. */
   vm_canvas_texture images;  /**< Texture of VM_CANVAS_IMAGES. */
} vm_canvas_gx2;

/**
 * @brief Compile the shader and allocate the textures. WHBGfxInit() first.
 *
 * @param gx2           Receives the drawer.
 * @param glyph_side    Width and height of the glyph texture.
 * @param image_width   Width of the image texture.
 * @param image_height  Its height.
 * @param error         Receives a reason on failure.
 * @param error_size    Size of @p error.
 *
 * @return false on failure; nothing is then held.
 */
bool
vm_canvas_gx2_init(vm_canvas_gx2 *gx2, uint32_t glyph_side, uint32_t image_width,
                   uint32_t image_height, char *error, size_t error_size);

/** @brief The shader pair's GLSL, for a program that compiles it itself. */
extern const char vm_canvas_vertex_glsl[];
extern const char vm_canvas_pixel_glsl[];

/**
 * @brief As vm_canvas_gx2_init(), with the shaders already compiled from the
 *        sources above. They become the drawer's, also on failure.
 */
bool
vm_canvas_gx2_init_compiled(vm_canvas_gx2 *gx2, GX2VertexShader *vertex, GX2PixelShader *pixel,
                            uint32_t glyph_side, uint32_t image_width, uint32_t image_height,
                            char *error, size_t error_size);

/** @brief Vertex memory the GPU can read, for vm_canvas_init(); free it with
 *         vm_canvas_gx2_free_vertices(). NULL if there is none. */
vm_canvas_vertex *
vm_canvas_gx2_alloc_vertices(uint32_t count);

/** @brief Free vm_canvas_gx2_alloc_vertices() memory (NULL is accepted). */
void
vm_canvas_gx2_free_vertices(vm_canvas_vertex *vertices);

/**
 * @brief Draw a canvas on the current render target, between WHBGfxBeginRender
 *        TV or DRC (and its clear) and the matching finish call.
 *
 * @note Turns the canvas's vertices from pixels into clip space where they
 *       are, so a canvas is drawn once and then described again. They must
 *       stay unchanged until the GPU is done.
 */
void
vm_canvas_gx2_draw(vm_canvas_gx2 *gx2, vm_canvas *canvas);

/**
 * @brief Free everything. Makes no GX2 call, so it may run after ProcUI has
 *        released the foreground; the GPU must be idle.
 */
void
vm_canvas_gx2_free(vm_canvas_gx2 *gx2);

#ifdef __cplusplus
}
#endif
