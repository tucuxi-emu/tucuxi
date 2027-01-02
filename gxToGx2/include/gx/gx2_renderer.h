/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief GX2 replay of normalized GX frames (Wii U only; needs wut).
 *
 * Draws a ::gx_frame: one vertex pool (clip-space positions, colour 0 and up
 * to eight texture coordinates), one GX2 draw per ::gx_frame_draw.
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
 * Textures outlive frames. A frame lists the images its draws sample; the
 * ones marked GX_FRAME_TEXTURE_CACHED (gx/frame_textures.h) are already in
 * the arena and are not touched, so a frame only uploads what is new. Images
 * are placed in the arena free space and their slots reused, so a frame keeps
 * its images between refreshes; an image that outgrows its slot or no longer
 * fits is uploaded or dropped. An image's smaller levels are the program's own
 * (gx_texture_image_levels()); none are made here.
 *
 * Every draw applies its state's depth test, blending and culling
 * (gx/cull.h). Logic op blending is not translated (drawn unblended).
 *
 * Both screens are drawn directly, at their own resolution, with the shown
 * part of the EFB placed by gx_screen_place(). The offscreen 640x528 EFB
 * (colour and depth) is not presented: copying it to a scan buffer stretches
 * all of it over the whole screen. It is there for EFB copies to textures
 * (ADR 0010).
 *
 * Use between WHBGfxInit() and WHBGfxShutdown(), on the thread that owns
 * GX2 and the shader table:
 *
 *     gx2_renderer_init(&renderer, gsh_bytes);
 *     gx2_renderer_set_tev(&renderer, &cache, vertex_shaders);  // when compiled
 *     gx2_renderer_upload(&renderer, frame, textures, &cache);  // per new frame
 *     WHBGfxBeginRender();
 *     WHBGfxBeginRenderTV();  ... gx2_renderer_draw(&renderer, WHBGfxGetTVColourBuffer(), WHBGfxGetTVDepthBuffer(), &tv); ...
 *     WHBGfxBeginRenderDRC(); ... gx2_renderer_draw(&renderer, WHBGfxGetDRCColourBuffer(), WHBGfxGetDRCDepthBuffer(), &drc); ...
 *     WHBGfxFinishRender();
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <gx2/context.h>
#include <gx2/sampler.h>
#include <gx2/shaders.h>
#include <gx2/surface.h>
#include <gx2/texture.h>
#include <gx2r/buffer.h>
#include <whb/gfx.h>

#include "gx/arena.h"
#include "gx/draw.h"
#include "gx/frame_textures.h"
#include "gx/screen.h"
#include "gx/shader_cache.h"
#include "gx/texture_cache.h"

/** Vertex shaders, one per texture coordinate count (0-8). */
#define GX2_RENDERER_VERTEX_SHADERS 9u
/** The GX embedded framebuffer's size. */
#define GX2_RENDERER_EFB_WIDTH 640u
#define GX2_RENDERER_EFB_HEIGHT 528u
/** Bytes for the textures held (pitch padding included). As RGBA8, those of
 *  one menu can take 7 MiB; a Wii U has 1 GiB for a program. */
#define GX2_RENDERER_TEXTURE_ARENA (32u * 1024u * 1024u)
/** Textures the renderer can hold across frames: the cache's slots. */
#define GX2_RENDERER_TEXTURES GX_TEXTURE_CACHE_SLOTS
_Static_assert(GX_ARENA_BLOCKS >= GX2_RENDERER_TEXTURES, "one arena block per texture");
_Static_assert(GX2_RENDERER_TEXTURES >= GX_FRAME_MAX_TEXTURES, "a frame fits in the cache");
_Static_assert(GX2_RENDERER_TEXTURES + GX_EFB_TEXTURES <= GX_FRAME_NO_TEXTURE,
               "a texture's place fits in a byte");

/** The square that a converting copy draws. */
typedef struct gx2_renderer_quad
{
   gx_frame_vertex vertices[4];
   float coords[4][3];
} gx2_renderer_quad;

typedef struct gx2_renderer
{
   WHBGfxShaderGroup group; /**< Fixed position/colour fallback shader. */
   GX2RBuffer vertices;     /**< gx_frame_vertex: position and two colours. */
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
   /** The one for the colour, if the alpha is drawn apart (gx/blend.h). */
   gx_shader_entry *color_shaders[GX_FRAME_MAX_STATES];
   uint8_t texture_of[GX_FRAME_MAX_STATES][GX_TEXMAPS]; /**< Cache slot per map. */
   uint8_t *uniforms;       /**< One 256-byte block per state, then one per copy. */
   const GX2PixelShader *copy_shader; /**< Converts EFB copies (gx/copy_glsl.h), or NULL. */
   gx2_renderer_quad *quad; /**< What it draws. */
   GX2Texture textures[GX2_RENDERER_TEXTURES]; /**< Images held, by cache slot. */
   /** Where the images are in `texture_arena`. An image is never moved while
    *  the GPU may read it. */
   gx_arena arena;
   uint8_t *texture_arena;  /**< GX2_RENDERER_TEXTURE_ARENA bytes. */
   GX2Texture white;        /**< 1x1 opaque white, for textures that did not decode. */
   GX2ColorBuffer efb;      /**< 640x528 offscreen colour target. */
   GX2DepthBuffer efb_depth;/**< Its depth buffer. */
   bool efb_ready;          /**< The EFB colour and depth surfaces exist. */
   /** The renderer's own GPU context for EFB drawing. GX2ClearColor and
    *  GX2ClearDepthStencilEx overwrite the GPU state on hardware (Cemu does
    *  not model it), so the EFB path sets this context again after them. */
   GX2ContextState *efb_context;
   /** Copies of the EFB, by the slot the guest's side gave them
    *  (gx/efb_textures.h), each with memory of its own once it is made. */
   GX2Texture efb_textures[GX_EFB_TEXTURES];
   uint32_t shown_first;    /**< First draw of the picture on the screens. */
   uint32_t copy_count;     /**< Copies of the uploaded frame. */
   uint32_t copies_done;    /**< Those already carried out. */
   bool copies_continue;    /**< The EFB still holds the frame before: do not clear. */
   gx_efb_copy copies[GX_FRAME_MAX_COPIES];
   uint8_t copy_slot[GX_FRAME_MAX_COPIES];
   float efb_clear[4];      /**< The guest's clear colour, RGBA. */
   float efb_clear_depth;   /**< And its clear depth. */
   /** The frame builder's texture cache: the images held and their slots.
    *  Shared with the guest-side build, so dropping an entry here makes the
    *  next frame decode the image again. NULL without a cache. */
   gx_texture_cache *texture_cache;

   /* Counters since init. */
   uint32_t tev_draws;      /**< Draws with their TEV shader. */
   uint32_t fallback_draws; /**< Draws with the fixed shader (shader not ready). */
   uint32_t missing_textures; /**< Texture bindings that used the white fallback. */
   uint32_t texture_uploads;   /**< Images given GPU memory. */
   uint32_t texture_reuses;    /**< Images kept from an earlier frame. */
   uint32_t mip_levels;        /**< Smaller levels uploaded. */
   uint32_t texture_evictions; /**< Held images dropped for room. */
   uint32_t efb_copies;        /**< Copies of the EFB made into textures. */
   uint32_t efb_copies_failed; /**< Copies not supported, or without memory. */
} gx2_renderer;

/**
 * Load the position/colour shader group (a .gsh image) and allocate vertex
 * buffers for GX_FRAME_MAX_VERTICES vertices and GX_FRAME_MAX_TEXCOORD_SETS
 * texture coordinate sets.
 */
bool
gx2_renderer_init(gx2_renderer *renderer, const void *gsh);

/**
 * Enable TEV shaders: the shader table to look draws up in, and the
 * pass-through vertex shaders for 0-8 texture coordinates
 * (gx_tev_vertex_glsl(), compiled in uniform block mode). Builds the fetch
 * shaders, and looks up the shaders of the frame already uploaded, if any.
 * The shaders stay owned by the caller. `copy` is the shader for copies of the
 * EFB that convert (gx_copy_pixel_glsl()); without it they are not made.
 *
 * @return false if a vertex shader is missing or lacks an expected input.
 */
bool
gx2_renderer_set_tev(gx2_renderer *renderer, gx_shader_cache *cache,
                     GX2VertexShader *const vertex[GX2_RENDERER_VERTEX_SHADERS],
                     const GX2PixelShader *copy);

/**
 * Copy a frame's vertices, draws and states into the renderer, look up (and
 * request) each state's shader, write its uniforms, and take its textures:
 * images marked cached are kept from earlier frames, new ones uploaded
 * with their mip levels. Textures the frame
 * does not sample stay held for later frames.
 * NULL clears the frame. `textures` may be NULL (draws then sample white).
 * If the frame starts by copying the picture of the frame before it to a
 * texture, that is done first, so call it outside a render block too.
 */
void
gx2_renderer_upload(gx2_renderer *renderer, const gx_frame *frame,
                    const gx_frame_textures *textures, gx_texture_cache *texture_cache);

/**
 * Issue the uploaded draws into a screen's buffers. Call between
 * WHBGfxBeginRenderTV/DRC() and the matching finish, after clearing.
 *
 * @param target The colour buffer being drawn.
 * @param depth  Its depth buffer.
 * @param view   Where the picture goes, from gx_screen_place().
 */
void
gx2_renderer_draw(gx2_renderer *renderer, const GX2ColorBuffer *target,
                  const GX2DepthBuffer *depth, const gx_screen_view *view);

/**
 * Whether the uploaded frame still has copies of the EFB to make into
 * textures. They are made once, so everything they show has to be right then.
 */
bool
gx2_renderer_copies_due(const gx2_renderer *renderer);

/** Whether the shaders of the draws that those copies show are all ready, or
 *  will never be; false until gx2_renderer_set_tev(). */
bool
gx2_renderer_copies_ready(const gx2_renderer *renderer);

/**
 * Draw the uploaded frame in the offscreen EFB and make its copies. Call
 * outside a WHBGfxBeginRender*() block; waits for the GPU.
 */
void
gx2_renderer_make_copies(gx2_renderer *renderer);

/**
 * As gx2_renderer_draw(), for the draws from @p first to @p end (not included)
 * only. For a frame dump, which looks at the picture after each.
 */
void
gx2_renderer_draw_range(gx2_renderer *renderer, const GX2ColorBuffer *target,
                        const GX2DepthBuffer *depth, const gx_screen_view *view,
                        uint32_t first, uint32_t end);

/** What gx2_renderer_make_copies_watched() is about to do, or has done. */
typedef enum gx2_renderer_step
{
   GX2_RENDERER_STEP_DRAW, /**< Draw `index` into the offscreen EFB. */
   GX2_RENDERER_STEP_COPY  /**< Copy `index` of the frame, and its clear. */
} gx2_renderer_step;

/**
 * As gx2_renderer_make_copies(), one draw or copy at a time.
 *
 * @param watch Called before (`done` false) and after each. It may use the GPU:
 *              the state is set again afterwards.
 */
void
gx2_renderer_make_copies_watched(gx2_renderer *renderer,
                                 void (*watch)(void *user, gx2_renderer_step step,
                                               uint32_t index, bool done),
                                 void *user);

/** Whether the shaders of all the uploaded frame's states are ready, or will
 *  never be; false until gx2_renderer_set_tev(). */
bool
gx2_renderer_shaders_ready(const gx2_renderer *renderer);

/** The texture a state's map samples, or NULL if that is the white one. */
const GX2Texture *
gx2_renderer_texture(const gx2_renderer *renderer, uint32_t state, unsigned map);

/** Release the shader group, buffers, fetch shaders and textures. */
void
gx2_renderer_free(gx2_renderer *renderer);
