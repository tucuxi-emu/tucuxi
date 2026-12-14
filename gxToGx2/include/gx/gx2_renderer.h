/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief GX2 replay of normalized GX frames (Wii U only; needs wut).
 *
 * Draws a ::gx_frame: one vertex pool (clip-space positions, colour 0 and up
 * to eight texture coordinates), one GX2 draw per GX primitive.
 *
 * With TEV shaders (gx2_renderer_set_tev()), each draw uses the pixel shader
 * of its state's shader ID from the shader table (gx/shader_cache.h), with
 * its TEV registers, konst colours and alpha references in a uniform block,
 * its textures bound to the sampler slots the ID assigns, and the
 * pass-through vertex shader for its coordinate count (gx/tev_glsl.h). A
 * draw whose shader is not compiled yet, or failed, uses the fixed
 * position/colour shader instead and is counted in `fallback_draws`; the
 * request goes to the table, so the shader is compiled for later frames.
 *
 * Everything the frame loop uses is allocated by gx2_renderer_init(), so
 * drawing never waits on the allocator, whose lock the compile thread holds
 * much of the time. Shader programs from the compile thread must be flushed
 * for the GPU (GX2Invalidate) before they are drawn with; vm_shader_compiler
 * does that.
 *
 * Every draw applies its state's depth test and blending. Culling stays off:
 * GX's front face through this clip space is not verified yet. Logic op
 * blending is not translated (drawn unblended).
 *
 * The 640x528 EFB is shown 4:3, pillarboxed in the middle of each render
 * target.
 *
 * Use between WHBGfxInit() and WHBGfxShutdown(), on the thread that owns
 * GX2 and the shader table:
 *
 *     gx2_renderer_init(&renderer, gsh_bytes);
 *     gx2_renderer_set_tev(&renderer, &cache, vertex_shaders);  // when compiled
 *     gx2_renderer_upload(&renderer, frame, textures);          // per new frame
 *     WHBGfxBeginRender();
 *     WHBGfxBeginRenderTV();  ... gx2_renderer_draw(&renderer, WHBGfxGetTVColourBuffer()); ...
 *     WHBGfxBeginRenderDRC(); ... gx2_renderer_draw(&renderer, WHBGfxGetDRCColourBuffer()); ...
 *     WHBGfxFinishRender();
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <gx2/sampler.h>
#include <gx2/shaders.h>
#include <gx2/surface.h>
#include <gx2/texture.h>
#include <gx2r/buffer.h>
#include <whb/gfx.h>

#include "gx/draw.h"
#include "gx/frame_textures.h"
#include "gx/shader_cache.h"

/** Vertex shaders, one per texture coordinate count (0-8). */
#define GX2_RENDERER_VERTEX_SHADERS 9u
/** Bytes for a frame's uploaded textures (pitch padding included). */
#define GX2_RENDERER_TEXTURE_ARENA (6u * 1024u * 1024u)

typedef struct gx2_renderer
{
   WHBGfxShaderGroup group; /**< Fixed position/colour fallback shader. */
   GX2RBuffer positions;    /**< vec4 clip-space positions. */
   GX2RBuffer colours;      /**< vec4 colours in 0..1. */
   GX2RBuffer coords;       /**< Eight vec3 texture coordinates per vertex. */
   gx_frame_draw draws[GX_FRAME_MAX_DRAWS]; /**< Draws of the uploaded frame. */
   uint32_t draw_count;
   bool ready;

   /* TEV path (gx2_renderer_set_tev). */
   gx_shader_cache *cache;  /**< Shader table, owned by the caller. */
   GX2VertexShader *vertex[GX2_RENDERER_VERTEX_SHADERS];
   GX2FetchShader fetch[GX2_RENDERER_VERTEX_SHADERS];
   uint8_t *fetch_programs[GX2_RENDERER_VERTEX_SHADERS];
   uint32_t fetch_sizes[GX2_RENDERER_VERTEX_SHADERS];
   bool tev;
   /** Per state of the uploaded frame: its state, table entry and textures. */
   uint32_t state_count;
   gx_draw_state states[GX_FRAME_MAX_STATES];
   gx_shader_entry *shaders[GX_FRAME_MAX_STATES];
   uint8_t texture_of[GX_FRAME_MAX_STATES][GX_TEXMAPS];
   uint8_t *uniforms;       /**< One 256-byte block per state. */
   GX2Texture textures[GX_FRAME_MAX_TEXTURES]; /**< Images in `texture_arena`. */
   uint32_t texture_count;
   uint8_t *texture_arena;  /**< GX2_RENDERER_TEXTURE_ARENA bytes, reused each frame. */
   GX2Texture white;        /**< 1x1 opaque white, for textures that did not decode. */

   /* Counters since init. */
   uint32_t tev_draws;      /**< Draws with their TEV shader. */
   uint32_t fallback_draws; /**< Draws with the fixed shader (shader not ready). */
   uint32_t missing_textures; /**< Texture bindings that used the white fallback. */
} gx2_renderer;

/**
 * Load the position/colour shader group (a .gsh image) and allocate vertex
 * buffers for GX_FRAME_MAX_VERTICES vertices.
 */
bool
gx2_renderer_init(gx2_renderer *renderer, const void *gsh);

/**
 * Enable TEV shaders: the shader table to look draws up in, and the
 * pass-through vertex shaders for 0-8 texture coordinates
 * (gx_tev_vertex_glsl(), compiled in uniform block mode). Builds the fetch
 * shaders, and looks up the shaders of the frame already uploaded, if any.
 * The shaders stay owned by the caller.
 *
 * @return false if a vertex shader is missing or lacks an expected input.
 */
bool
gx2_renderer_set_tev(gx2_renderer *renderer, gx_shader_cache *cache,
                     GX2VertexShader *const vertex[GX2_RENDERER_VERTEX_SHADERS]);

/**
 * Copy a frame's vertices, draws and states into the renderer, look up (and
 * request) each state's shader, write its uniforms, and upload its decoded
 * textures. NULL clears the frame. `textures` may be NULL (draws then sample
 * white).
 */
void
gx2_renderer_upload(gx2_renderer *renderer, const gx_frame *frame,
                    const gx_frame_textures *textures);

/**
 * Issue the uploaded draws into the current render target. Call between
 * WHBGfxBeginRenderTV/DRC() and the matching finish, after clearing.
 *
 * @param target The colour buffer being drawn, for the 4:3 viewport.
 */
void
gx2_renderer_draw(gx2_renderer *renderer, const GX2ColorBuffer *target);

/** Release the shader group, buffers, fetch shaders and textures. */
void
gx2_renderer_free(gx2_renderer *renderer);
