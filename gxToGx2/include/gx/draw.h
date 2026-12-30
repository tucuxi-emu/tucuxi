/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Normalized GX frames: the draws between two frame boundaries, in
 *        clip space, ready for a GX2 replay.
 *
 * A frame builder sits on a FIFO decoder. It shadows XF state, and for every
 * primitive it decodes the vertices, takes the positions through the loaded
 * position matrix, projection and viewport to clip space, and appends them to
 * one shared vertex pool. The renderer then needs no GX knowledge beyond the
 * primitive type: one vertex buffer, and one draw per GX primitive, except that
 * consecutive lists (quads, triangles, lines or points) with the same state are
 * joined into one.
 *
 * Covered: direct vertex attributes in any VAT and format that
 * gx_vertex_decode() handles, indexed attributes once a memory accessor is
 * set with gx_frame_builder_set_memory(), per-vertex or default position
 * matrices, perspective and orthographic projections, and the viewport.
 * Texture coordinates go through XF's texgen (gx_xf_texgen()), so each vertex
 * carries the s, t, q the TEV samples with. Each draw names a gx_draw_state:
 * the TEV stages, the texture maps they sample and the blend, depth, alpha
 * test and cull state, decoded from the BP shadow when the draw was made.
 * The two colours are XF's colour channels, already lit (gx/lighting.h). Not
 * yet covered: emboss and colour texgens (#GX_FRAME_FLAG_TEXGEN_UNSUPPORTED).
 *
 * The serialized form (packet version 7) is big-endian:
 *
 *     header   magic 'GXP1', version 7, draw count, vertex count, flags,
 *              state count, texture coordinates per vertex  (28 bytes)
 *     draws    primitive, first vertex, vertex count, state   (16 bytes each)
 *     states   one gx_draw_state record each        (GX_PACKET_STATE_SIZE)
 *     vertices clip x, y, z, w as floats, two RGBA8 colours, then s, t, q
 *              floats for each texture coordinate (24 + 12 * coordinates each)
 *
 * The state record layout is documented at gx_frame_serialize().
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gx/bp_state.h"
#include "gx/fifo.h"
#include "gx/lighting.h"
#include "gx/palettes.h"
#include "gx/texture.h"
#include "gx/vertex.h"
#include "gx/xf_state.h"

/** Serialized magic, big-endian ('GXP1'). */
#define GX_PACKET_MAGIC 0x47585031u
/** Serialized format version. */
#define GX_PACKET_VERSION 7u
/** Serialized header size in bytes. */
#define GX_PACKET_HEADER_SIZE 28u
/** Serialized bytes per draw. */
#define GX_PACKET_DRAW_SIZE 16u
/** Serialized bytes per draw state. */
#define GX_PACKET_STATE_SIZE 780u
/** Serialized bytes per vertex before its texture coordinates. */
#define GX_PACKET_VERTEX_SIZE 24u
/** Serialized bytes per texture coordinate of a vertex (s, t, q). */
#define GX_PACKET_TEXCOORD_SIZE 12u

/** Frame flag: at least one draw had no projection loaded, so its positions
 *  are untransformed object coordinates. */
#define GX_FRAME_FLAG_UNTRANSFORMED 0x1u
/** Frame flag: at least one draw used an emboss or colour texgen, whose
 *  coordinates are left at (0, 0, 1). */
#define GX_FRAME_FLAG_TEXGEN_UNSUPPORTED 0x2u

/** Bytes of TMEM that TLUT loads and texture TLUT offsets address: 10-bit
 *  offsets in 512-byte units. libogc counts both from TMEM 0x80000, the half
 *  that holds palettes, so the shadow covers that half. */
#define GX_TMEM_TLUT_SIZE 0x80000u

/** Draws one frame has room for. How many it takes is the builder's
 *  `draw_limit`, a setting. */
#define GX_FRAME_MAX_DRAWS 4096u
/** The usual `draw_limit`: above what a Wii U redraws 60 times a second at
 *  WPCE's cost per draw (about 1,800). Titles have needed more than 512. */
#define GX_FRAME_DEFAULT_DRAWS 2048u
/** Vertices one frame can hold across all of its draws: a full screen of
 *  2x2-pixel quads (Wii Static draws about 87,000 quads a frame). */
#define GX_FRAME_MAX_VERTICES 393216u
/** Texture coordinate sets (s, t, q) one frame can hold across all of its
 *  draws: each vertex of a draw takes gx_draw_state.texcoords of them. */
#define GX_FRAME_MAX_TEXCOORD_SETS 393216u
/** Distinct draw states one frame can hold: one per draw at most. */
#define GX_FRAME_MAX_STATES GX_FRAME_MAX_DRAWS
/** EFB copies one frame can record. */
#define GX_FRAME_MAX_COPIES 24u
/** Texture coordinates a vertex can have (GX generates up to eight). */
#define GX_FRAME_TEXCOORDS 8u

/** One vertex in clip space. Its texture coordinates are in the frame's
 *  pool, found through its draw (gx_frame_vertex_texcoords()). */
typedef struct gx_frame_vertex
{
   float position[4]; /**< Clip-space x, y, z, w (GX2 depth convention). */
   uint8_t color[4];  /**< Colour channel 0, RGBA8. */
   uint8_t color1[4]; /**< Colour channel 1, RGBA8. */
} gx_frame_vertex;

/**
 * Everything about how a draw is shaded, decoded from the BP and XF shadows
 * when it was made. Entries a draw does not use are zero: TEV stages from
 * gen.tev_stages on, and texture maps outside `texmaps`, so two draws that
 * shade the same way have equal states.
 */
typedef struct gx_draw_state
{
   gx_gen_mode gen;        /**< Active texgens, colour channels, stages, cull. */
   uint8_t texcoords;      /**< Texture coordinates XF generated per vertex. */
   uint8_t texmaps;        /**< Bit n: an active stage samples texture map n. */
   gx_tev_stage stages[GX_TEV_STAGES];      /**< The first gen.tev_stages. */
   gx_texture_map maps[GX_TEXMAPS];         /**< Those in `texmaps`. */
   int16_t tev_registers[GX_TEV_REGISTERS][4]; /**< PREV, REG0-REG2, RGBA. */
   int16_t tev_konst[GX_TEV_REGISTERS][4];     /**< K0-K3, RGBA. */
   uint8_t swap_tables[GX_TEV_SWAP_TABLES][4]; /**< Channel sources, 0 R .. 3 A. */
   gx_blend_mode blend;
   gx_z_mode depth;
   gx_alpha_compare alpha;
   gx_scissor scissor;     /**< The scissor offset is in the vertices already. */
   gx_sizes sizes;
   gx_dst_alpha dst_alpha;
   gx_fog fog;
   gx_z_texture z_texture;
} gx_draw_state;

/** One GX primitive. */
typedef struct gx_frame_draw
{
   uint32_t primitive; /**< #gx_primitive. */
   uint32_t first;     /**< First vertex in the frame's pool. */
   uint32_t count;     /**< Vertices in this draw. */
   uint32_t state;     /**< Index into gx_frame.states. */
   /** First set in gx_frame.texcoords: the draw's vertices follow in order,
    *  each with its state's `texcoords` sets (s, t, q). */
   uint32_t texcoord_first;
} gx_frame_draw;

/** The draws of one frame. */
typedef struct gx_frame
{
   uint32_t draw_count;
   uint32_t vertex_count;
   uint32_t state_count;
   uint32_t copy_count;      /**< EFB copies in `copies`. */
   uint32_t dropped_copies;  /**< Copies skipped: the frame was full. */
   uint32_t flags;          /**< GX_FRAME_FLAG_* bits. */
   uint32_t dropped_draws;  /**< Draws skipped: unsupported or no room. */
   uint32_t texcoord_count; /**< Sets in use in `texcoords`. */
   /** First draw of the picture to show; not 0 when earlier frames were kept
    *  for their copies (gx_frame_append()). */
   uint32_t shown_first;
   gx_frame_draw draws[GX_FRAME_MAX_DRAWS];
   gx_draw_state states[GX_FRAME_MAX_STATES];
   /** Each state in its serialized form: how the builder tells states apart
    *  without comparing struct padding, and what gx_frame_serialize() writes. */
   uint8_t state_records[GX_FRAME_MAX_STATES][GX_PACKET_STATE_SIZE];
   /** EFB copies in command order, with the draw index they followed. */
   gx_efb_copy copies[GX_FRAME_MAX_COPIES];
   gx_frame_vertex vertices[GX_FRAME_MAX_VERTICES];
   /** Generated texture coordinates of every draw, packed: only the sets a
    *  draw's state generates are stored. */
   float texcoords[GX_FRAME_MAX_TEXCOORD_SETS][3];
} gx_frame;

/** Ends the current epoch of guest memory writes; returns its number. */
typedef uint32_t (*gx_memory_epoch)(void *user);

/** Whether guest memory may have been written after an epoch ended. A write may
 *  go unnoticed, as long as that is rare. */
typedef bool (*gx_memory_written)(void *user, uint32_t address, uint32_t size, uint32_t epoch);

/** Builder state; pass it as the decoder callbacks' user pointer. */
typedef struct gx_frame_builder
{
   gx_fifo_decoder *decoder; /**< Decoder whose CP state describes the draws. */
   gx_xf_state xf;           /**< XF shadow, fed by gx_frame_builder_on_xf(). */
   gx_bp_state bp;           /**< BP shadow, fed by gx_frame_builder_on_bp(). */
   gx_frame *frame;          /**< Frame being filled. */
   gx_vertex_status last_error; /**< Why the last dropped draw was dropped. */
   gx_memory_read memory_read; /**< Guest memory for indexed attributes, or NULL. */
   void *memory_user;        /**< Passed to memory_read and the two below. */
   gx_memory_epoch memory_epoch; /**< Set with memory_written, or NULL. */
   gx_memory_written memory_written; /**< Which texels may be new, or NULL. */
   uint8_t *tmem;            /**< Palette half of TMEM (#GX_TMEM_TLUT_SIZE), or NULL. */
   uint32_t tlut_copies;     /**< TLUT loads copied into `tmem`. */
   uint32_t tlut_failures;   /**< TLUT loads that could not be copied. */
   gx_palettes palettes;     /**< The palettes that draws saw. */
   /** Texture invalidates seen: after one, an image drawn before may have new
    *  texels in guest memory. */
   uint32_t texture_invalidates;
   /** The last state of `frame` is what the registers still describe, so a
    *  draw can use it without building its own. */
   bool state_current;
   gx_lighting lighting;     /**< Decoded from `xf` while `lighting_current`. */
   bool lighting_current;    /**< No channel register or light changed since. */
   bool general_only;        /**< Use neither gx/vertex_loop.h nor
                              *   gx/vertex_batch.h, to compare with them. */
   /** Vertices that needed the general path, which is several times slower. */
   uint64_t general_vertices;
   float clips[64][4][4];    /**< For a draw whose vertices name their matrices. */
   uint32_t states_built;    /**< Draw states built from the registers. */
   uint32_t draw_limit;      /**< Most draws a frame takes (gx_frame_builder_set_draw_limit()). */
   /** Most draws a frame wanted. Over the limit it is an upper bound: draws
    *  that were dropped might have joined each other. */
   uint32_t peak_draws;
} gx_frame_builder;

/**
 * Set how many draws a frame takes before the rest are dropped.
 *
 * @param builder Initialized builder; the limit counts from its next draw.
 * @param limit   1 to #GX_FRAME_MAX_DRAWS; what is outside is brought inside,
 *                and 0 means #GX_FRAME_DEFAULT_DRAWS.
 */
void
gx_frame_builder_set_draw_limit(gx_frame_builder *builder, uint32_t limit);

/** Empty a frame. */
void
gx_frame_clear(gx_frame *frame);

/**
 * Copy a frame's contents: its counts and flags, and only the draws, states
 * (with their records) and vertices in use, so a mostly empty frame costs
 * little to copy. Used to hand a completed frame to another thread.
 *
 * @param[out] destination Frame to overwrite; entries past the counts are
 *                         left as they were.
 * @param source           Frame to copy.
 *
 * @return false for NULL arguments or counts over the frame limits.
 */
bool
gx_frame_copy(gx_frame *destination, const gx_frame *source);

/** Whether a frame copies the EFB to a texture. */
bool
gx_frame_copies_to_texture(const gx_frame *frame);

/**
 * Whether a frame begins by copying the EFB to a texture, before it draws or
 * clears anything: what it copies is then the picture of the frame before.
 */
bool
gx_frame_copies_previous(const gx_frame *frame);

/**
 * Add a later frame to one that nobody has taken yet, so that the copies to
 * textures in either are not lost. All draws and copies are kept in order;
 * only the later frame's picture is shown (`shown_first`).
 *
 * @return false, with @p frame unchanged, if both do not fit in one frame.
 */
bool
gx_frame_append(gx_frame *frame, const gx_frame *later);

/**
 * The texture coordinates of one vertex, from the pool of the draw that holds
 * it.
 *
 * @param frame  Frame holding the vertex.
 * @param index  Vertex index.
 * @param count  Receives the number of sets (s, t, q); 0 when no draw holds
 *               the vertex or its state generates none.
 *
 * @return The first of `*count` sets, or NULL when there are none.
 */
const float *
gx_frame_vertex_texcoords(const gx_frame *frame, uint32_t index, uint32_t *count);

/**
 * Bind a builder to a decoder and a destination frame. The frame is cleared;
 * the XF shadow is reset.
 *
 * @return true on success, false for NULL arguments.
 */
bool
gx_frame_builder_init(gx_frame_builder *builder,
                      gx_fifo_decoder *decoder,
                      gx_frame *frame);

/**
 * Give the builder access to guest memory so indexed vertex attributes can be
 * resolved. Without it (the default) indexed draws are dropped with
 * #GX_VERTEX_INDEXED.
 *
 * @param builder Builder from gx_frame_builder_init().
 * @param read    Accessor, or NULL to forget a previous one.
 * @param user    Passed to @p read.
 */
void
gx_frame_builder_set_memory(gx_frame_builder *builder, gx_memory_read read, void *user);

/**
 * Tell the builder how to ask which guest memory was written, so that only
 * textures that may have changed are read again. Without it every texture in
 * use is read after each invalidate.
 *
 * @param builder Builder; its memory callback's user pointer is passed on.
 * @param epoch   Ends an epoch and returns its number.
 * @param written Whether a range was written after an epoch.
 */
void
gx_frame_builder_set_writes(gx_frame_builder *builder, gx_memory_epoch epoch,
                            gx_memory_written written);

/**
 * Give the builder TMEM to copy palettes into. On every TLUT load (BP 0x65)
 * the builder then copies the palette from guest memory, through the memory
 * accessor, into `tmem` at the load's offset, as the hardware does at that
 * moment. Without TMEM (the default) or without an accessor, loads are only
 * shadowed and counted as failures.
 *
 * @param builder Builder from gx_frame_builder_init().
 * @param tmem    #GX_TMEM_TLUT_SIZE bytes owned by the caller, or NULL. The
 *                contents are not cleared.
 */
void
gx_frame_builder_set_tmem(gx_frame_builder *builder, uint8_t *tmem);

/** FIFO BP-load callback: updates the builder's BP shadow and copies TLUT
 *  loads into TMEM (gx_frame_builder_set_tmem()). */
void
gx_frame_builder_on_bp(void *user, uint8_t command, uint32_t value);

/** FIFO XF-load callback: updates the builder's XF shadow. */
void
gx_frame_builder_on_xf(void *user, uint16_t address, const uint8_t *values, unsigned count);

/**
 * FIFO primitive callback: decodes, transforms and appends one draw, with
 * its texture coordinates and its state. A draw whose state equals the
 * previous draw's shares that state entry. A list primitive (quads,
 * triangles, lines, points) with the same primitive and state as the
 * previous draw, and no EFB copy between them, extends that draw instead of
 * taking a new one, so many small GX_Begin/GX_End pairs fit in the frame.
 *
 * A draw whose vertices cannot be decoded, or that does not fit, is counted in
 * gx_frame.dropped_draws and leaves the frame otherwise unchanged.
 */
void
gx_frame_builder_on_primitive(void *user,
                              const gx_primitive_command *command,
                              const uint8_t *vertices);

/** Serialized size of a frame in bytes. */
size_t
gx_frame_serialized_size(const gx_frame *frame);

/**
 * Decode the BP and XF shadows into the state a draw made now would have.
 *
 * @param builder  Builder whose shadows to read.
 * @param[out] out Receives the state; unused stages and maps are zero.
 *
 * @return false for NULL arguments.
 */
bool
gx_frame_builder_state(const gx_frame_builder *builder, gx_draw_state *out);

/**
 * The palette a colour-indexed texture map reads: the one its draw saw
 * (gx_texture_map.palette), or if that is not known or not kept any more, TMEM
 * from the map's TLUT offset. In the map's TLUT format.
 *
 * @param builder  Builder with TMEM.
 * @param map      Texture map, e.g. from a gx_draw_state.
 * @param[out] out Palette pointing into the builder; it has an entry for any
 *                 index the format can hold, unless TMEM ends before.
 *
 * @return false without TMEM, for NULL arguments or an offset outside TMEM.
 */
bool
gx_frame_builder_tlut(const gx_frame_builder *builder, const gx_texture_map *map,
                      gx_tlut *out);

/**
 * Decode a texture map's image from guest memory to linear RGBA8, with its
 * palette from TMEM for the colour-indexed formats.
 *
 * @param builder   Builder with a memory accessor (and TMEM for C4/C8/C14X2).
 * @param map       Texture map, e.g. from a gx_draw_state.
 * @param[out] rgba gx_texture_image_rgba_size() bytes, row-major, R, G, B, A: the
 *                  image, then its smaller levels.
 * @param rgba_size Bytes available at @p rgba.
 *
 * @return false if the image is not in readable memory, a palette is
 *         needed but unavailable, or gx_texture_decode() fails.
 */
bool
gx_frame_builder_decode_texture(const gx_frame_builder *builder, const gx_texture_map *map,
                                uint8_t *rgba, size_t rgba_size);

/**
 * Serialize a frame in the big-endian packet format.
 *
 * Each state record (#GX_PACKET_STATE_SIZE bytes) holds, in order: gen mode
 * (texgens, colour channels, TEV stages, cull mode, indirect stages),
 * texcoords, texmaps and a zero byte; 16 TEV stages of 26 bytes (colour
 * combiner a, b, c, d, bias, subtract, clamp, scale, dest; the alpha
 * combiner likewise; ras swap, tex swap, texmap, texcoord, texture enabled,
 * channel, konst colour, konst alpha); 8 texture maps of 24 bytes (address
 * u32, width u16, height u16, format, wrap s, wrap t, mag filter, min filter,
 * min LOD, max LOD, TLUT format, TLUT offset u32, mip filter, LOD bias, anisotropy and a zero); TEV registers and konst
 * colours as 32 s16 values; 16 swap table bytes; blend (blend, logic op,
 * colour update, alpha update, subtract, source, destination, logic); depth
 * (test, func, update, zero); alpha test (ref0, ref1, comp0, comp1, logic,
 * three zeros); scissor box (x, y, width, height, each u16); line and point
 * size; fixed alpha (on, value); the 11 fog registers from BP 0xE8, u32 each;
 * depth texture (operation, type, depth and a zero, bias u32).
 *
 * @return true on success, false for invalid arguments or too small a buffer.
 */
bool
gx_frame_serialize(const gx_frame *frame, uint8_t *buffer, size_t capacity, size_t *written);

/**
 * Parse a serialized frame, rejecting anything malformed: wrong magic or
 * version, counts over the limits, draws outside the vertex pool or naming a
 * missing state, unknown primitives, out-of-range state fields or truncated
 * data.
 *
 * @return true on success.
 */
bool
gx_frame_deserialize(gx_frame *frame, const uint8_t *buffer, size_t length);
