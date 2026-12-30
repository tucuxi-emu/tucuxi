/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Shadow of the GX transform unit (XF) state that positions depend on.
 *
 * XF is GX's vertex transform engine. Software loads it with 0x10 FIFO
 * commands: addresses 0x0000-0x00FF hold the position/texture matrices, and
 * the registers at 0x1000-0x1057 hold, among others, the viewport and the
 * projection. This module keeps the parts needed to take a vertex position to
 * clip space, and to generate its texture coordinates, the way the hardware
 * would. Register layouts follow Dolphin's `VideoCommon/XFMemory.h`.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gx/vertex.h"

/** Words of XF matrix memory tracked (position/texture matrices). */
#define GX_XF_MATRIX_WORDS 0x100u
/** First XF register address. */
#define GX_XF_REGISTER_BASE 0x1000u
/** Number of XF registers tracked (0x1000-0x1057). */
#define GX_XF_REGISTER_COUNT 0x58u

/** First XF post-transform (dual texture) matrix word. */
#define GX_XF_POST_MATRIX_BASE 0x0500u
/** Words of post-transform matrix memory (0x0500-0x05FF). */
#define GX_XF_POST_MATRIX_WORDS 0x100u

/** First XF normal matrix word: rows of three words, not four. */
#define GX_XF_NORMAL_MATRIX_BASE 0x0400u
/** Words of normal matrix memory (0x0400-0x045F). */
#define GX_XF_NORMAL_MATRIX_WORDS 0x60u

/** First XF light word: eight lights of 16 words (gx/lighting.h). */
#define GX_XF_LIGHT_BASE 0x0600u
/** Words of light memory (0x0600-0x067F). */
#define GX_XF_LIGHT_WORDS 0x80u

/** XF register: number of colour channels (bits 0-1). */
#define GX_XF_NUM_CHANNELS 0x1009u
/** XF registers: ambient colour of channels 0 and 1, RGBA8. */
#define GX_XF_AMBIENT0 0x100Au
/** XF registers: material colour of channels 0 and 1, RGBA8. */
#define GX_XF_MATERIAL0 0x100Cu
/** XF registers: how red, green and blue of channels 0 and 1 are lit. */
#define GX_XF_COLOR_CONTROL0 0x100Eu
/** XF registers: how alpha of channels 0 and 1 is lit. */
#define GX_XF_ALPHA_CONTROL0 0x1010u
/** XF register: dual texture transform enable (bit 0). */
#define GX_XF_DUALTEX 0x1012u
/** XF register: default matrix indices: position in bits 0-5, then texture
 *  matrices 0-3 in 6-bit fields from bit 6. */
#define GX_XF_MATINDEX_A 0x1018u
/** XF register: default texture matrix indices 4-7, 6 bits each. */
#define GX_XF_MATINDEX_B 0x1019u
/** XF register: number of texture coordinates generated (bits 0-3). */
#define GX_XF_NUM_TEXGENS 0x103Fu
/** XF registers: one texgen description per coordinate (TexMtxInfo). */
#define GX_XF_TEXGEN0 0x1040u
/** XF registers: one post-transform description per coordinate (PostMtxInfo). */
#define GX_XF_POST_TEXGEN0 0x1050u
/** Texture coordinates XF can generate. */
#define GX_XF_TEXGENS 8u
/** XF registers: viewport scale x/y/z, then offset x/y/z (floats). */
#define GX_XF_VIEWPORT 0x101Au
/** XF registers: six projection parameters, then the projection type. */
#define GX_XF_PROJECTION 0x1020u
/** XF register: projection type, 0 perspective, 1 orthographic. */
#define GX_XF_PROJECTION_TYPE 0x1026u

/** Hardware adds this to viewport origins (and scissor coordinates). */
#define GX_XF_VIEWPORT_BIAS 342.0f
/** The farthest depth, in the units of the viewport's z scale and offset. */
#define GX_XF_DEPTH_MAX 16777215.0f
/** Embedded framebuffer size the current renderer assumes. */
#define GX_EFB_WIDTH 640.0f
#define GX_EFB_HEIGHT 528.0f

typedef struct gx_xf_state {
   uint32_t matrices[GX_XF_MATRIX_WORDS];       /**< Raw matrix words. */
   uint32_t post_matrices[GX_XF_POST_MATRIX_WORDS]; /**< Raw post-transform words. */
   uint32_t normal_matrices[GX_XF_NORMAL_MATRIX_WORDS]; /**< Raw normal matrix words. */
   uint32_t lights[GX_XF_LIGHT_WORDS];          /**< Raw light words. */
   uint32_t registers[GX_XF_REGISTER_COUNT];    /**< Raw register words. */
   bool projection_loaded; /**< Set once any projection register is written. */
   bool viewport_loaded;   /**< Set once any viewport register is written. */
} gx_xf_state;

/** Zero all state, as after reset. */
void
gx_xf_reset(gx_xf_state *state);

/**
 * Apply an XF load. `values` holds `count` big-endian words for consecutive
 * addresses from `address`, exactly as they follow a 0x10 command. Addresses
 * outside the tracked ranges are ignored.
 */
void
gx_xf_load(gx_xf_state *state, uint16_t address, const uint8_t *values, unsigned count);

/** Result of generating one texture coordinate. */
typedef enum gx_texgen_status {
   GX_TEXGEN_OK = 0,      /**< Generated. */
   GX_TEXGEN_UNSUPPORTED, /**< Emboss or colour texgen; the output is 0, 0, 1. */
   GX_TEXGEN_INVALID      /**< NULL arguments or texgen >= #GX_XF_TEXGENS. */
} gx_texgen_status;

/** Read a tracked word as a float; 0 for untracked addresses. */
float
gx_xf_float(const gx_xf_state *state, uint32_t address);

/**
 * Transform an object-space position to the renderer's clip space.
 *
 * The position goes through the 3x4 position matrix at `matrix_index` (a row
 * index, as in MATINDEX: matrix n starts at XF address n*4), then the loaded
 * projection. The viewport is then expressed relative to the
 * GX_EFB_WIDTH x GX_EFB_HEIGHT framebuffer, so a full-EFB viewport is the
 * identity. GX's clip-space depth range [-w, 0] (near to far) is remapped to
 * the [-w, w] range GX2 uses, or to the part of it that the viewport's depth
 * range names. (GX clips to the near and far planes before it applies that
 * range; here a narrower range clips later than the hardware would.)
 *
 * @param state        XF shadow.
 * @param matrix_index Position matrix row index (0-63).
 * @param position     Object-space x, y, z.
 * @param clip         Output x, y, z, w.
 *
 * @return false if no projection has been loaded yet; `clip` is then the
 *         untransformed position with w = 1.
 */
bool
gx_xf_transform_position(const gx_xf_state *state,
                         uint32_t matrix_index,
                         const float position[3],
                         float clip[4]);

/**
 * Everything gx_xf_transform_position() does, as one matrix (by rows) for the
 * position matrix at row `matrix_index`: position, projection and viewport.
 *
 * @return false if no projection has been loaded yet; the matrix is then the
 *         identity.
 */
bool
gx_xf_clip_matrix(const gx_xf_state *state, uint32_t matrix_index, float clip[4][4]);

/** Take an object-space position through a gx_xf_clip_matrix(). */
void
gx_xf_apply_clip(const float clip[4][4], const float position[3], float out[4]);

/**
 * Transform an object-space position to view space, with the 3x4 matrix at
 * row `matrix_index`: where the lights are.
 */
void
gx_xf_view_position(const gx_xf_state *state,
                    uint32_t matrix_index,
                    const float position[3],
                    float view[3]);

/**
 * Transform a normal to view space and make it one unit long. XF uses the
 * 3x3 normal matrix at row `matrix_index` modulo 32, the position matrix's
 * index. A zero normal stays zero.
 */
void
gx_xf_view_normal(const gx_xf_state *state,
                  uint32_t matrix_index,
                  const float normal[3],
                  float view[3]);

/**
 * Number of texture coordinates XF generates per vertex (the NUM_TEXGENS
 * register, clamped to #GX_XF_TEXGENS).
 */
unsigned
gx_xf_texgen_count(const gx_xf_state *state);

/**
 * A texgen as one matrix (by rows) from (s, t, 1) of a vertex texture
 * coordinate to (s, t, q), for vertices without matrix indices.
 *
 * @param state         XF shadow.
 * @param texgen        Coordinate to generate, below #GX_XF_TEXGENS.
 * @param[out] texcoord Vertex texture coordinate it reads.
 * @param[out] m        Receives the matrix.
 *
 * @return false for a texgen that is not one: another source, emboss,
 *         colour, or a normalized dual texture transform.
 */
bool
gx_xf_texgen_matrix(const gx_xf_state *state, unsigned texgen, unsigned *texcoord,
                    float m[3][3]);

/** What a texture coordinate generator starts from. */
typedef struct gx_xf_texgen_source
{
   gx_attr attribute; /**< Position, normal or a texture coordinate. */
   bool third;        /**< Its third number counts; else 1 stands there. */
   bool dual;         /**< There is a second matrix. */
   bool normalize;    /**< The vector is normalized before it. */
} gx_xf_texgen_source;

/**
 * gx_xf_texgen() for many vertices: its matrices, for (a, b, c, 1).
 *
 * @param state  XF state.
 * @param texgen Generator, below gx_xf_texgen_count().
 * @param[out] source What the matrices take.
 * @param[out] first  To s, t, q.
 * @param[out] post   From (s, t, q, 1) to the coordinate; only with `dual`.
 *
 * @return false if gx_xf_texgen() is needed: not a regular generator, or one
 *         that starts from a tangent.
 */
bool
gx_xf_texgen_describe(const gx_xf_state *state, unsigned texgen, gx_xf_texgen_source *source,
                      float first[3][4], float post[3][4]);

/**
 * Generate texture coordinate `texgen` for a decoded vertex, as XF does for a
 * regular texgen.
 *
 * The source row (position, normal, binormals or one of the vertex's eight
 * texture coordinates as (s, t, 1)) is taken through the texture matrix
 * named by the vertex's texture matrix index, or by MATINDEX A/B when the
 * vertex has none. A 2x4 matrix (ST projection) gives s and t with q = 1; a
 * 3x4 matrix (STQ) also gives q. With the AB11 input form the third input
 * component is 1. When dual texture transform is enabled, the result is then
 * optionally normalized and taken through the post-transform matrix.
 *
 * @param state  XF shadow.
 * @param texgen Coordinate to generate, 0-7.
 * @param vertex Decoded vertex.
 * @param out    s, t, q. The renderer divides by q per pixel for projective
 *               coordinates.
 *
 * @return A #gx_texgen_status.
 */
gx_texgen_status
gx_xf_texgen(const gx_xf_state *state, unsigned texgen, const gx_vertex *vertex, float out[3]);
