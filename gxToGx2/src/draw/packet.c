/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief GX primitives to normalized clip-space frames, and their wire format.
 */

#include "gx/draw.h"

#include "gx/texture_image.h"

#include <string.h>

#include "gx/vertex_batch.h"
#include "gx/vertex_loop.h"

static void
write_be32(uint8_t *bytes, uint32_t value)
{
   bytes[0] = (uint8_t) (value >> 24);
   bytes[1] = (uint8_t) (value >> 16);
   bytes[2] = (uint8_t) (value >> 8);
   bytes[3] = (uint8_t) value;
}

static uint32_t
read_be32(const uint8_t *bytes)
{
   return ((uint32_t) bytes[0] << 24) | ((uint32_t) bytes[1] << 16) |
          ((uint32_t) bytes[2] << 8) | (uint32_t) bytes[3];
}

static void
write_float(uint8_t *bytes, float value)
{
   uint32_t bits;
   memcpy(&bits, &value, sizeof(bits));
   write_be32(bytes, bits);
}

static float
read_float(const uint8_t *bytes)
{
   const uint32_t bits = read_be32(bytes);
   float value;
   memcpy(&value, &bits, sizeof(value));
   return value;
}

static void
write_be16(uint8_t *bytes, uint16_t value)
{
   bytes[0] = (uint8_t) (value >> 8);
   bytes[1] = (uint8_t) value;
}

static uint16_t
read_be16(const uint8_t *bytes)
{
   return (uint16_t) (((uint32_t) bytes[0] << 8) | bytes[1]);
}

static uint8_t
unit_to_u8(float value)
{
   if (!(value > 0.0f)) {
      return 0;
   }
   if (value >= 1.0f) {
      return 255;
   }
   return (uint8_t) (value * 255.0f + 0.5f);
}

void
gx_frame_clear(gx_frame *frame)
{
   if (frame) {
      frame->draw_count = 0;
      frame->vertex_count = 0;
      frame->state_count = 0;
      frame->copy_count = 0;
      frame->dropped_copies = 0;
      frame->flags = 0;
      frame->dropped_draws = 0;
      frame->texcoord_count = 0;
      frame->shown_first = 0;
   }
}

void
gx_frame_builder_set_draw_limit(gx_frame_builder *builder, uint32_t limit)
{
   builder->draw_limit = limit == 0u                 ? GX_FRAME_DEFAULT_DRAWS
                         : limit > GX_FRAME_MAX_DRAWS ? GX_FRAME_MAX_DRAWS
                                                      : limit;
}

static void
note_draws(gx_frame_builder *builder, uint32_t draws)
{
   if (draws > builder->peak_draws) {
      builder->peak_draws = draws;
   }
}

bool
gx_frame_copies_to_texture(const gx_frame *frame)
{
   for (uint32_t i = 0; i < frame->copy_count; i++) {
      if (!frame->copies[i].to_xfb) {
         return true;
      }
   }
   return false;
}

bool
gx_frame_copies_previous(const gx_frame *frame)
{
   for (uint32_t i = 0; i < frame->copy_count && frame->copies[i].draw_index == 0; i++) {
      if (!frame->copies[i].to_xfb) {
         return true;
      }
      if (frame->copies[i].clear) {
         return false;
      }
   }
   return false;
}

bool
gx_frame_append(gx_frame *frame, const gx_frame *later)
{
   if (later->draw_count > GX_FRAME_MAX_DRAWS - frame->draw_count ||
       later->state_count > GX_FRAME_MAX_STATES - frame->state_count ||
       later->copy_count > GX_FRAME_MAX_COPIES - frame->copy_count ||
       later->vertex_count > GX_FRAME_MAX_VERTICES - frame->vertex_count ||
       later->texcoord_count > GX_FRAME_MAX_TEXCOORD_SETS - frame->texcoord_count) {
      return false;
   }
   for (uint32_t i = 0; i < later->draw_count; i++) {
      gx_frame_draw *draw = &frame->draws[frame->draw_count + i];
      *draw = later->draws[i];
      draw->first += frame->vertex_count;
      draw->state += frame->state_count;
      draw->texcoord_first += frame->texcoord_count;
   }
   for (uint32_t i = 0; i < later->copy_count; i++) {
      gx_efb_copy *copy = &frame->copies[frame->copy_count + i];
      *copy = later->copies[i];
      copy->draw_index += frame->draw_count;
   }
   memcpy(&frame->states[frame->state_count], later->states,
          later->state_count * sizeof(later->states[0]));
   memcpy(&frame->state_records[frame->state_count], later->state_records,
          later->state_count * sizeof(later->state_records[0]));
   memcpy(&frame->vertices[frame->vertex_count], later->vertices,
          later->vertex_count * sizeof(later->vertices[0]));
   memcpy(&frame->texcoords[frame->texcoord_count], later->texcoords,
          later->texcoord_count * sizeof(later->texcoords[0]));
   frame->shown_first = frame->draw_count + later->shown_first;
   frame->draw_count += later->draw_count;
   frame->state_count += later->state_count;
   frame->copy_count += later->copy_count;
   frame->vertex_count += later->vertex_count;
   frame->texcoord_count += later->texcoord_count;
   frame->dropped_copies += later->dropped_copies;
   frame->dropped_draws += later->dropped_draws;
   frame->flags |= later->flags;
   return true;
}

bool
gx_frame_copy(gx_frame *destination, const gx_frame *source)
{
   if (!destination || !source || source->draw_count > GX_FRAME_MAX_DRAWS ||
       source->state_count > GX_FRAME_MAX_STATES ||
       source->copy_count > GX_FRAME_MAX_COPIES ||
       source->vertex_count > GX_FRAME_MAX_VERTICES ||
       source->texcoord_count > GX_FRAME_MAX_TEXCOORD_SETS) {
      return false;
   }
   destination->texcoord_count = source->texcoord_count;
   destination->shown_first = source->shown_first;
   destination->draw_count = source->draw_count;
   destination->vertex_count = source->vertex_count;
   destination->state_count = source->state_count;
   destination->copy_count = source->copy_count;
   destination->dropped_copies = source->dropped_copies;
   destination->flags = source->flags;
   destination->dropped_draws = source->dropped_draws;
   memcpy(destination->draws, source->draws, source->draw_count * sizeof(source->draws[0]));
   memcpy(destination->states, source->states, source->state_count * sizeof(source->states[0]));
   memcpy(destination->state_records, source->state_records,
          source->state_count * sizeof(source->state_records[0]));
   memcpy(destination->copies, source->copies,
          source->copy_count * sizeof(source->copies[0]));
   memcpy(destination->vertices, source->vertices,
          source->vertex_count * sizeof(source->vertices[0]));
   memcpy(destination->texcoords, source->texcoords,
          source->texcoord_count * sizeof(source->texcoords[0]));
   return true;
}

/* Texture coordinate sets each vertex of a draw holds: its state's count. */
static uint32_t
draw_texcoords(const gx_frame *frame, const gx_frame_draw *draw)
{
   return draw->state < frame->state_count ? frame->states[draw->state].texcoords : 0u;
}

const float *
gx_frame_vertex_texcoords(const gx_frame *frame, uint32_t index, uint32_t *count)
{
   if (count) {
      *count = 0;
   }
   if (!frame || !count) {
      return NULL;
   }
   for (uint32_t d = 0; d < frame->draw_count && d < GX_FRAME_MAX_DRAWS; d++) {
      const gx_frame_draw *draw = &frame->draws[d];
      if (index < draw->first || index - draw->first >= draw->count) {
         continue;
      }
      const uint32_t sets = draw_texcoords(frame, draw);
      const uint64_t set = (uint64_t) draw->texcoord_first + (uint64_t) (index - draw->first) * sets;
      if (sets == 0 || set + sets > frame->texcoord_count) {
         return NULL;
      }
      *count = sets;
      return frame->texcoords[set];
   }
   return NULL;
}

bool
gx_frame_builder_init(gx_frame_builder *builder,
                      gx_fifo_decoder *decoder,
                      gx_frame *frame)
{
   if (!builder || !decoder || !frame) {
      return false;
   }
   builder->decoder = decoder;
   builder->frame = frame;
   builder->last_error = GX_VERTEX_OK;
   builder->memory_read = NULL;
   builder->memory_user = NULL;
   builder->memory_epoch = NULL;
   builder->memory_written = NULL;
   builder->tmem = NULL;
   builder->tlut_copies = 0;
   builder->tlut_failures = 0;
   gx_palettes_reset(&builder->palettes);
   builder->state_current = false;
   builder->lighting_current = false;
   builder->general_only = false;
   builder->general_vertices = 0;
   builder->states_built = 0;
   builder->draw_limit = GX_FRAME_DEFAULT_DRAWS;
   builder->peak_draws = 0;
   gx_xf_reset(&builder->xf);
   gx_bp_reset(&builder->bp);
   gx_frame_clear(frame);
   return true;
}

void
gx_frame_builder_set_memory(gx_frame_builder *builder, gx_memory_read read, void *user)
{
   if (builder) {
      builder->memory_read = read;
      builder->memory_user = user;
   }
}

void
gx_frame_builder_set_writes(gx_frame_builder *builder, gx_memory_epoch epoch,
                            gx_memory_written written)
{
   if (builder) {
      builder->memory_epoch = epoch;
      builder->memory_written = written;
   }
}

void
gx_frame_builder_set_tmem(gx_frame_builder *builder, uint8_t *tmem)
{
   if (builder) {
      builder->tmem = tmem;
   }
}

/* Copy the palette of the TLUT load just shadowed into TMEM (Dolphin
 * BPStructs.cpp, BPMEM_LOADTLUT1). A load that would run past TMEM, or whose
 * source is not readable memory, copies nothing. */
static void
copy_tlut(gx_frame_builder *builder)
{
   gx_tlut_load load;
   gx_bp_tlut_load(&builder->bp, &load);
   const uint8_t *source = NULL;
   if (builder->tmem && builder->memory_read && load.size != 0 &&
       load.tmem_offset <= GX_TMEM_TLUT_SIZE &&
       load.size <= GX_TMEM_TLUT_SIZE - load.tmem_offset) {
      source = builder->memory_read(builder->memory_user, load.source, load.size);
   }
   if (!source) {
      builder->tlut_failures++;
      return;
   }
   uint8_t *target = builder->tmem + load.tmem_offset;
   if (memcmp(target, source, load.size) != 0) {
      memcpy(target, source, load.size);
      builder->state_current = false; /* A draw's state names its palette. */
   }
   builder->tlut_copies++;
}

/* Record the EFB copy a 0x52 write triggered, in draw order. */
static void
record_efb_copy(gx_frame_builder *builder)
{
   gx_frame *frame = builder->frame;
   gx_efb_copy copy;
   if (!gx_bp_efb_copy(&builder->bp, &copy)) {
      return;
   }
   copy.draw_index = frame->draw_count;
   /* A program that shows an empty screen copies it to the XFB over and over
    * without a frame of its own: only the last of those counts, and they must
    * not use up the room for others. */
   if (copy.to_xfb && frame->copy_count > 0) {
      gx_efb_copy *last = &frame->copies[frame->copy_count - 1u];
      if (last->to_xfb && last->draw_index == copy.draw_index) {
         const bool cleared = last->clear && !copy.clear;
         if (!cleared) {
            *last = copy;
         }
         return;
      }
   }
   if (frame->copy_count == GX_FRAME_MAX_COPIES) {
      frame->dropped_copies++;
      return;
   }
   frame->copies[frame->copy_count++] = copy;
}

void
gx_frame_builder_on_bp(void *user, uint8_t command, uint32_t value)
{
   gx_frame_builder *builder = user;
   if (!builder) {
      return;
   }
   if (command == GX_BP_TEX_INVALIDATE) {
      builder->texture_invalidates++;
   }
   const uint32_t before = builder->bp.regs[command];
   const bool action = gx_bp_load(&builder->bp, command, value);
   /* The TEV registers are write-through: one address holds a colour and a
    * constant in turn, so an equal value can still change the state. */
   if (builder->bp.regs[command] != before ||
       (command >= GX_BP_TEV_REGISTER0 &&
        command < GX_BP_TEV_REGISTER0 + 2u * GX_TEV_REGISTERS)) {
      builder->state_current = false;
   }
   if (action) {
      if (command == GX_BP_TLUT_LOAD) {
         copy_tlut(builder);
      }
      if (command == GX_BP_COPY_EXECUTE) {
         record_efb_copy(builder);
      }
   }
}

/* Bytes of palette a map can read: TMEM may end before the format does. */
static uint32_t
palette_size(const gx_texture_map *map)
{
   const uint32_t size = gx_palette_size(map->format);
   const uint32_t left = GX_TMEM_TLUT_SIZE - map->tlut_offset;
   return size < left ? size : left;
}

/* Keep the palettes in TMEM that a state's maps read, and name them there. */
static void
keep_palettes(gx_frame_builder *builder, gx_draw_state *state)
{
   for (unsigned i = 0; i < GX_TEXMAPS; i++) {
      gx_texture_map *map = &state->maps[i];
      if (builder->tmem && (state->texmaps & (1u << i)) && gx_texture_uses_tlut(map->format) &&
          map->tlut_offset < GX_TMEM_TLUT_SIZE) {
         map->palette = gx_palettes_keep(&builder->palettes, builder->tmem + map->tlut_offset,
                                         palette_size(map));
      }
   }
}

static bool
same_palettes(const gx_draw_state *a, const gx_draw_state *b)
{
   for (unsigned i = 0; i < GX_TEXMAPS; i++) {
      if (a->maps[i].palette != b->maps[i].palette) {
         return false;
      }
   }
   return true;
}

bool
gx_frame_builder_tlut(const gx_frame_builder *builder, const gx_texture_map *map,
                      gx_tlut *out)
{
   if (!builder || !map || !out || !builder->tmem ||
       map->tlut_offset >= GX_TMEM_TLUT_SIZE) {
      return false;
   }
   const uint32_t size = palette_size(map);
   out->format = map->tlut_format;
   out->entries = gx_palettes_find(&builder->palettes, map->palette, size);
   out->count = size / 2u;
   if (!out->entries) {
      out->entries = builder->tmem + map->tlut_offset;
      out->count = (GX_TMEM_TLUT_SIZE - map->tlut_offset) / 2u;
   }
   return true;
}

bool
gx_frame_builder_decode_texture(const gx_frame_builder *builder, const gx_texture_map *map,
                                uint8_t *rgba, size_t rgba_size)
{
   if (!builder || !map || !rgba || !builder->memory_read) {
      return false;
   }
   const uint32_t size = gx_texture_image_size(map);
   if (size == 0 || rgba_size < gx_texture_image_rgba_size(map)) {
      return false;
   }
   gx_tlut tlut;
   const gx_tlut *palette = NULL;
   if (gx_texture_uses_tlut(map->format)) {
      if (!gx_frame_builder_tlut(builder, map, &tlut)) {
         return false;
      }
      palette = &tlut;
   }
   const uint8_t *image = builder->memory_read(builder->memory_user, map->address, size);
   if (!image) {
      return false;
   }
   const unsigned levels = gx_texture_image_levels(map);
   for (unsigned level = 0; level < levels; level++) {
      unsigned width, height;
      if (!gx_texture_level_size(map->width, map->height, level, &width, &height) ||
          !gx_texture_decode_level(map->format, map->width, map->height, level, image, size,
                                   palette, rgba, rgba_size)) {
         return false;
      }
      const size_t bytes = (size_t) width * height * 4u;
      rgba += bytes;
      rgba_size -= bytes;
   }
   return true;
}

void
gx_frame_builder_on_xf(void *user, uint16_t address, const uint8_t *values, unsigned count)
{
   gx_frame_builder *builder = user;
   if (builder) {
      gx_xf_load(&builder->xf, address, values, count);
      /* Matrices and lights lie below the registers. */
      if ((uint32_t) address + count > GX_XF_REGISTER_BASE) {
         builder->state_current = false;
      }
      if (gx_lighting_affected(address, count)) {
         builder->lighting_current = false;
      }
   }
}

bool
gx_frame_builder_state(const gx_frame_builder *builder, gx_draw_state *out)
{
   if (!builder || !out) {
      return false;
   }
   memset(out, 0, sizeof(*out));
   gx_bp_gen_mode(&builder->bp, &out->gen);
   out->texcoords = (uint8_t) gx_xf_texgen_count(&builder->xf);
   const unsigned stages =
      out->gen.tev_stages > GX_TEV_STAGES ? GX_TEV_STAGES : out->gen.tev_stages;
   for (unsigned i = 0; i < stages; i++) {
      gx_bp_tev_stage(&builder->bp, i, &out->stages[i]);
      if (out->stages[i].texture_enabled) {
         out->texmaps |= (uint8_t) (1u << out->stages[i].texmap);
      }
   }
   for (unsigned map = 0; map < GX_TEXMAPS; map++) {
      if (out->texmaps & (1u << map)) {
         gx_bp_texture_map(&builder->bp, map, &out->maps[map]);
      }
   }
   memcpy(out->tev_registers, builder->bp.tev_registers, sizeof(out->tev_registers));
   memcpy(out->tev_konst, builder->bp.tev_konst, sizeof(out->tev_konst));
   for (unsigned table = 0; table < GX_TEV_SWAP_TABLES; table++) {
      gx_bp_swap_table(&builder->bp, table, out->swap_tables[table]);
   }
   gx_bp_pixel_output(&builder->bp, &out->blend, &out->dst_alpha);
   gx_bp_z_mode(&builder->bp, &out->depth);
   gx_bp_alpha_compare(&builder->bp, &out->alpha);
   gx_bp_scissor(&builder->bp, &out->scissor);
   gx_bp_sizes(&builder->bp, &out->sizes);
   gx_bp_fog(&builder->bp, &out->fog);
   gx_bp_z_texture(&builder->bp, &out->z_texture);
   return true;
}

/* State records: see gx_frame_serialize() for the layout. */

/* The fog registers in the order of their numbers. */
#define FOG_WORDS (sizeof(gx_fog) / sizeof(uint32_t))
_Static_assert(sizeof(gx_fog) == 11u * sizeof(uint32_t), "gx_fog is eleven registers");

static uint8_t *
put_combiner(uint8_t *p, const gx_tev_combiner *c)
{
   p[0] = c->a;
   p[1] = c->b;
   p[2] = c->c;
   p[3] = c->d;
   p[4] = c->bias;
   p[5] = c->subtract;
   p[6] = c->clamp;
   p[7] = c->scale;
   p[8] = c->dest;
   return p + 9;
}

static const uint8_t *
get_combiner(const uint8_t *p, gx_tev_combiner *c)
{
   c->a = p[0];
   c->b = p[1];
   c->c = p[2];
   c->d = p[3];
   c->bias = p[4];
   c->subtract = p[5] != 0;
   c->clamp = p[6] != 0;
   c->scale = p[7];
   c->dest = p[8];
   return p + 9;
}

static void
encode_state(const gx_draw_state *state, uint8_t record[GX_PACKET_STATE_SIZE])
{
   memset(record, 0, GX_PACKET_STATE_SIZE);
   uint8_t *p = record;
   p[0] = state->gen.texgens;
   p[1] = state->gen.color_channels;
   p[2] = state->gen.tev_stages;
   p[3] = state->gen.cull_mode;
   p[4] = state->gen.indirect_stages;
   p[5] = state->texcoords;
   p[6] = state->texmaps;
   p += 8;
   for (unsigned i = 0; i < GX_TEV_STAGES; i++) {
      const gx_tev_stage *stage = &state->stages[i];
      p = put_combiner(p, &stage->color);
      p = put_combiner(p, &stage->alpha);
      p[0] = stage->ras_swap;
      p[1] = stage->tex_swap;
      p[2] = stage->texmap;
      p[3] = stage->texcoord;
      p[4] = stage->texture_enabled;
      p[5] = stage->channel;
      p[6] = stage->konst_color;
      p[7] = stage->konst_alpha;
      p += 8;
   }
   for (unsigned i = 0; i < GX_TEXMAPS; i++) {
      const gx_texture_map *map = &state->maps[i];
      write_be32(p, map->address);
      write_be16(p + 4, map->width);
      write_be16(p + 6, map->height);
      p[8] = map->format;
      p[9] = map->wrap_s;
      p[10] = map->wrap_t;
      p[11] = map->mag_filter;
      p[12] = map->min_filter;
      p[13] = map->min_lod;
      p[14] = map->max_lod;
      p[15] = map->tlut_format;
      write_be32(p + 16, map->tlut_offset);
      p[20] = map->mip_filter;
      p[21] = (uint8_t) map->lod_bias;
      p[22] = map->anisotropy;
      p += 24;
   }
   for (unsigned r = 0; r < GX_TEV_REGISTERS; r++) {
      for (unsigned c = 0; c < 4; c++) {
         write_be16(p, (uint16_t) state->tev_registers[r][c]);
         write_be16(p + 2u * GX_TEV_REGISTERS * 4u, (uint16_t) state->tev_konst[r][c]);
         p += 2;
      }
   }
   p += 2u * GX_TEV_REGISTERS * 4u;
   memcpy(p, state->swap_tables, sizeof(state->swap_tables));
   p += sizeof(state->swap_tables);
   p[0] = state->blend.blend;
   p[1] = state->blend.logic_op;
   p[2] = state->blend.color_update;
   p[3] = state->blend.alpha_update;
   p[4] = state->blend.subtract;
   p[5] = state->blend.source;
   p[6] = state->blend.destination;
   p[7] = state->blend.logic;
   p += 8;
   p[0] = state->depth.test;
   p[1] = state->depth.func;
   p[2] = state->depth.update;
   p += 4;
   p[0] = state->alpha.ref0;
   p[1] = state->alpha.ref1;
   p[2] = state->alpha.comp0;
   p[3] = state->alpha.comp1;
   p[4] = state->alpha.logic;
   p += 8;
   write_be16(p, state->scissor.x);
   write_be16(p + 2, state->scissor.y);
   write_be16(p + 4, state->scissor.width);
   write_be16(p + 6, state->scissor.height);
   p[8] = state->sizes.line;
   p[9] = state->sizes.point;
   p[10] = state->dst_alpha.enable;
   p[11] = state->dst_alpha.value;
   p += 12;
   uint32_t fog[FOG_WORDS];
   memcpy(fog, &state->fog, sizeof(fog));
   for (unsigned i = 0; i < FOG_WORDS; i++, p += 4) {
      write_be32(p, fog[i]);
   }
   p[0] = state->z_texture.op;
   p[1] = state->z_texture.type;
   p[2] = state->z_texture.depth;
   write_be32(p + 4, state->z_texture.bias);
}

/* Decode a record, rejecting values no builder produces. */
static bool
decode_state(const uint8_t record[GX_PACKET_STATE_SIZE], gx_draw_state *state)
{
   memset(state, 0, sizeof(*state));
   const uint8_t *p = record;
   state->gen.texgens = p[0];
   state->gen.color_channels = p[1];
   state->gen.tev_stages = p[2];
   state->gen.cull_mode = p[3];
   state->gen.indirect_stages = p[4];
   state->texcoords = p[5];
   state->texmaps = p[6];
   if (state->gen.tev_stages > GX_TEV_STAGES || state->texcoords > GX_FRAME_TEXCOORDS ||
       state->gen.cull_mode > 3u) {
      return false;
   }
   p += 8;
   for (unsigned i = 0; i < GX_TEV_STAGES; i++) {
      gx_tev_stage *stage = &state->stages[i];
      p = get_combiner(p, &stage->color);
      p = get_combiner(p, &stage->alpha);
      stage->ras_swap = p[0];
      stage->tex_swap = p[1];
      stage->texmap = p[2];
      stage->texcoord = p[3];
      stage->texture_enabled = p[4] != 0;
      stage->channel = p[5];
      stage->konst_color = p[6];
      stage->konst_alpha = p[7];
      if (stage->texmap >= GX_TEXMAPS || stage->texcoord >= GX_FRAME_TEXCOORDS ||
          stage->ras_swap >= GX_TEV_SWAP_TABLES || stage->tex_swap >= GX_TEV_SWAP_TABLES) {
         return false;
      }
      p += 8;
   }
   for (unsigned i = 0; i < GX_TEXMAPS; i++) {
      gx_texture_map *map = &state->maps[i];
      map->address = read_be32(p);
      map->width = read_be16(p + 4);
      map->height = read_be16(p + 6);
      map->format = p[8];
      map->wrap_s = p[9];
      map->wrap_t = p[10];
      map->mag_filter = p[11];
      map->min_filter = p[12];
      map->min_lod = p[13];
      map->max_lod = p[14];
      map->tlut_format = p[15];
      map->tlut_offset = read_be32(p + 16);
      map->mip_filter = p[20];
      map->lod_bias = (int8_t) p[21];
      map->anisotropy = p[22];
      p += 24;
   }
   for (unsigned r = 0; r < GX_TEV_REGISTERS; r++) {
      for (unsigned c = 0; c < 4; c++) {
         state->tev_registers[r][c] = (int16_t) read_be16(p);
         state->tev_konst[r][c] = (int16_t) read_be16(p + 2u * GX_TEV_REGISTERS * 4u);
         p += 2;
      }
   }
   p += 2u * GX_TEV_REGISTERS * 4u;
   memcpy(state->swap_tables, p, sizeof(state->swap_tables));
   for (unsigned t = 0; t < GX_TEV_SWAP_TABLES; t++) {
      for (unsigned c = 0; c < 4; c++) {
         if (state->swap_tables[t][c] > 3u) {
            return false;
         }
      }
   }
   p += sizeof(state->swap_tables);
   state->blend.blend = p[0] != 0;
   state->blend.logic_op = p[1] != 0;
   state->blend.color_update = p[2] != 0;
   state->blend.alpha_update = p[3] != 0;
   state->blend.subtract = p[4] != 0;
   state->blend.source = p[5];
   state->blend.destination = p[6];
   state->blend.logic = p[7];
   p += 8;
   state->depth.test = p[0] != 0;
   state->depth.func = p[1];
   state->depth.update = p[2] != 0;
   p += 4;
   state->alpha.ref0 = p[0];
   state->alpha.ref1 = p[1];
   state->alpha.comp0 = p[2];
   state->alpha.comp1 = p[3];
   state->alpha.logic = p[4];
   p += 8;
   state->scissor.x = read_be16(p);
   state->scissor.y = read_be16(p + 2);
   state->scissor.width = read_be16(p + 4);
   state->scissor.height = read_be16(p + 6);
   state->sizes.line = p[8];
   state->sizes.point = p[9];
   state->dst_alpha.enable = p[10] != 0;
   state->dst_alpha.value = p[11];
   p += 12;
   uint32_t fog[FOG_WORDS];
   for (unsigned i = 0; i < FOG_WORDS; i++, p += 4) {
      fog[i] = read_be32(p);
   }
   memcpy(&state->fog, fog, sizeof(fog));
   state->z_texture.op = p[0];
   state->z_texture.type = p[1];
   state->z_texture.depth = p[2] != 0;
   state->z_texture.bias = read_be32(p + 4);
   return state->z_texture.op <= 2u &&
          state->scissor.x + state->scissor.width <= GX_BP_EFB_WIDTH &&
          state->scissor.y + state->scissor.height <= GX_BP_EFB_HEIGHT;
}

/* The state index for a draw made now: the previous draw's when equal,
 * otherwise a new entry. There is always room: at most one per draw.
 * Sets *same when the previous entry was reused. */
static uint32_t
draw_state_index(gx_frame_builder *builder, gx_frame *frame, bool *same)
{
   if (builder->state_current && frame->state_count > 0) {
      *same = true;
      return frame->state_count - 1u;
   }
   gx_draw_state state;
   uint8_t record[GX_PACKET_STATE_SIZE];
   gx_frame_builder_state(builder, &state);
   keep_palettes(builder, &state);
   builder->states_built++;
   encode_state(&state, record);
   builder->state_current = true;
   *same = frame->state_count > 0 &&
           memcmp(frame->state_records[frame->state_count - 1u], record, sizeof(record)) == 0 &&
           same_palettes(&frame->states[frame->state_count - 1u], &state);
   if (*same) {
      return frame->state_count - 1u;
   }
   frame->states[frame->state_count] = state;
   memcpy(frame->state_records[frame->state_count], record, sizeof(record));
   return frame->state_count++;
}

/* Whether a primitive's vertices form independent pieces (quads, triangles,
 * lines, points), so two such draws can be joined into one. Strips and fans
 * connect each vertex to the previous ones and cannot. */
static bool
primitive_is_list(uint32_t primitive)
{
   return primitive == GX_PRIMITIVE_QUADS || primitive == GX_PRIMITIVE_QUADS_2 ||
          primitive == GX_PRIMITIVE_TRIANGLES || primitive == GX_PRIMITIVE_LINES ||
          primitive == GX_PRIMITIVE_POINTS;
}

/* The draw a new list primitive can extend: the last one, when it has the
 * same primitive, its vertices and texture coordinates end where the new
 * ones start and no EFB copy came after it. The caller still checks that
 * the state is the same. */
static gx_frame_draw *
mergeable_draw(gx_frame *frame, uint32_t primitive, uint32_t first, uint32_t texcoord_first)
{
   if (frame->draw_count == 0 || !primitive_is_list(primitive)) {
      return NULL;
   }
   gx_frame_draw *last = &frame->draws[frame->draw_count - 1u];
   if (last->primitive != primitive || last->first + last->count != first ||
       last->texcoord_first + last->count * draw_texcoords(frame, last) != texcoord_first) {
      return NULL;
   }
   if (frame->copy_count > 0 &&
       frame->copies[frame->copy_count - 1u].draw_index == frame->draw_count) {
      return NULL;
   }
   return last;
}

/* The vertex's own colours as XF takes them. A lone colour 1 stands in for
 * colour 0, and a missing colour is white. */
static void
vertex_colors(const gx_vertex *vertex, uint8_t out[GX_CHANNELS][4])
{
   memset(out, 0xFF, GX_CHANNELS * 4u);
   unsigned channel = 0;
   for (unsigned i = 0; i < GX_CHANNELS; i++) {
      if (vertex->present[GX_ATTR_CLR0 + i]) {
         for (unsigned c = 0; c < 4; c++) {
            out[channel][c] = unit_to_u8(vertex->colors[i][c]);
         }
         channel++;
      }
   }
}

/* Both colour channels of a vertex. */
static void
light_vertex(const gx_frame_builder *builder, uint32_t matrix, const gx_vertex *vertex,
             gx_frame_vertex *out)
{
   const gx_lighting *lighting = &builder->lighting;
   float view[3] = { 0 };
   float normal[3] = { 0 };
   if (lighting->needs_normal) {
      gx_xf_view_position(&builder->xf, matrix, vertex->position, view);
      gx_xf_view_normal(&builder->xf, matrix, vertex->normals[0], normal);
   }
   uint8_t own[GX_CHANNELS][4];
   uint8_t lit[GX_CHANNELS][4];
   vertex_colors(vertex, own);
   gx_lighting_vertex(lighting, view, normal, own, lit);
   memcpy(out->color, lit[0], sizeof(out->color));
   memcpy(out->color1, lit[1], sizeof(out->color1));
}

/* gx_xf_clip_matrix(), moved by the scissor offset, which GX subtracts from
 * the place of every pixel. */
static bool
clip_matrix(const gx_frame_builder *builder, uint32_t matrix, float clip[4][4])
{
   int x, y;
   if (!gx_xf_clip_matrix(&builder->xf, matrix, clip)) {
      return false;
   }
   gx_bp_scissor_offset(&builder->bp, &x, &y);
   if (x != 0 || y != 0) {
      for (unsigned c = 0; c < 4; c++) {
         clip[0][c] -= (float) x / (GX_EFB_WIDTH * 0.5f) * clip[3][c];
         clip[1][c] += (float) y / (GX_EFB_HEIGHT * 0.5f) * clip[3][c];
      }
   }
   return true;
}

/* Append a draw's vertices, whatever their format. `clip` is the matrix for
 * position matrix `matrix`, which vertices without an index use. False, with
 * last_error set, if one cannot be decoded. */
static bool
general_loop(gx_frame_builder *builder, const gx_primitive_command *command,
             const gx_vertex_format *format, const uint8_t *vertices, uint32_t matrix,
             float clip[4][4], unsigned texgens, uint32_t *flags)
{
   gx_frame *frame = builder->frame;
   for (uint32_t i = 0; i < command->count; i++) {
      gx_vertex vertex;
      const gx_vertex_status status = gx_vertex_decode_format(
         format, &builder->decoder->cp, command->vat, vertices + i * command->vertex_size,
         command->vertex_size, builder->memory_read, builder->memory_user, &vertex);
      if (status != GX_VERTEX_OK) {
         builder->last_error = status;
         return false;
      }
      if (vertex.present[GX_ATTR_POSMTXIDX] && (vertex.matrix_index[0] & 0x3Fu) != matrix) {
         matrix = vertex.matrix_index[0] & 0x3Fu;
         clip_matrix(builder, matrix, clip);
      }
      gx_frame_vertex *out = &frame->vertices[frame->vertex_count++];
      gx_xf_apply_clip(clip, vertex.position, out->position);
      light_vertex(builder, matrix, &vertex, out);
      for (unsigned t = 0; t < texgens; t++) {
         float *set = frame->texcoords[frame->texcoord_count++];
         set[0] = set[1] = 0.0f;
         set[2] = 1.0f;
         if (gx_xf_texgen(&builder->xf, t, &vertex, set) != GX_TEXGEN_OK) {
            *flags |= GX_FRAME_FLAG_TEXGEN_UNSUPPORTED;
         }
      }
   }
   return true;
}

/* gx/vertex_batch.h's path. False if the draw does not fit it. */
static bool
batch_loop(gx_frame_builder *builder, const gx_primitive_command *command,
           const gx_vertex_format *format, const uint8_t *vertices, const float clip[4][4])
{
   gx_frame *frame = builder->frame;
   gx_vertex_batch batch;
   if (!gx_vertex_batch_prepare(&batch, format, &builder->decoder->cp, &builder->xf,
                                &builder->lighting, vertices, command->count,
                                builder->memory_read, builder->memory_user)) {
      return false;
   }
   const float(*clips)[4][4] = (const float(*)[4][4]) clip;
   if (batch.matrix_index) {
      uint64_t known = 0;
      for (uint32_t i = 0; i < command->count; i++) {
         const uint32_t matrix = vertices[i * batch.size] & 0x3Fu;
         if (!(known & (1ull << matrix))) {
            known |= 1ull << matrix;
            clip_matrix(builder, matrix, builder->clips[matrix]);
         }
      }
      clips = (const float(*)[4][4]) builder->clips;
   }
   gx_vertex_batch_run(&batch, vertices, command->count, clips,
                       &frame->vertices[frame->vertex_count],
                       &frame->texcoords[frame->texcoord_count]);
   frame->vertex_count += command->count;
   frame->texcoord_count += (uint32_t) command->count * batch.texgens;
   return true;
}

/* Whether a triangle or quad has all its corners in one place. GX draws
 * nothing then, but its texture would still have to be found. Only the draws of
 * one shape are looked at: that is how text is drawn. */
static bool
has_no_size(const gx_frame *frame, uint32_t first, const gx_primitive_command *command)
{
   if (command->primitive > GX_PRIMITIVE_TRIANGLE_FAN || command->count > 4u) {
      return false;
   }
   const gx_frame_vertex *corner = &frame->vertices[first];
   for (uint32_t i = 1; i < command->count; i++) {
      if (memcmp(corner[i].position, corner[0].position, sizeof(corner[0].position)) != 0) {
         return false;
      }
   }
   return true;
}

void
gx_frame_builder_on_primitive(void *user,
                              const gx_primitive_command *command,
                              const uint8_t *vertices)
{
   gx_frame_builder *builder = user;
   if (!builder || !builder->frame) {
      return;
   }
   gx_frame *frame = builder->frame;
   if (!builder->decoder || !command || !vertices || command->count == 0 ||
       command->primitive > GX_PRIMITIVE_POINTS) {
      frame->dropped_draws++;
      builder->last_error = GX_VERTEX_INVALID_ARGUMENT;
      return;
   }
   /* A full draw list is checked after decoding: the draw may still join
    * the last one. */
   const unsigned texgens = gx_xf_texgen_count(&builder->xf);
   if (command->count > GX_FRAME_MAX_VERTICES - frame->vertex_count ||
       (uint32_t) command->count * texgens >
          GX_FRAME_MAX_TEXCOORD_SETS - frame->texcoord_count) {
      frame->dropped_draws++;
      builder->last_error = GX_VERTEX_SHORT;
      return;
   }

   const gx_cp_state *cp = &builder->decoder->cp;
   const uint32_t first = frame->vertex_count;
   const uint32_t texcoord_first = frame->texcoord_count;
   gx_vertex_format built = { .built = false };
   const gx_vertex_format *format = command->format;
   if (!format) {
      gx_vertex_format_update(&built, cp, command->vat);
      format = &built;
   }
   if (!builder->lighting_current) {
      gx_lighting_from_xf(&builder->xf, &builder->lighting);
      builder->lighting_current = true;
   }
   const uint32_t matrix = cp->matrix_index_a & 0x3Fu;
   float clip[4][4];
   uint32_t flags =
      clip_matrix(builder, matrix, clip) ? 0u : GX_FRAME_FLAG_UNTRANSFORMED;
   gx_vertex_loop loop;
   if (!builder->general_only &&
       gx_vertex_loop_prepare(&loop, format, &builder->xf, &builder->lighting, clip)) {
      gx_vertex_loop_run(&loop, vertices, command->count, &frame->vertices[first],
                         &frame->texcoords[texcoord_first]);
      frame->vertex_count += command->count;
      frame->texcoord_count += (uint32_t) command->count * texgens;
   } else if (builder->general_only ||
              !batch_loop(builder, command, format, vertices, (const float(*)[4]) clip)) {
      builder->general_vertices += command->count;
      if (!general_loop(builder, command, format, vertices, matrix, clip, texgens, &flags)) {
         /* Roll back: the draw is all or nothing. */
         frame->vertex_count = first;
         frame->texcoord_count = texcoord_first;
         frame->dropped_draws++;
         return;
      }
   }

   /* The first shape stays all the same: a frame without a draw is not shown. */
   if (frame->draw_count != 0u && flags == 0u && has_no_size(frame, first, command)) {
      frame->vertex_count = first;
      frame->texcoord_count = texcoord_first;
      return;
   }

   /* Homebrew often draws one quad per GX_Begin with nothing changed in
    * between; joining those keeps thousands of them within the frame. */
   gx_frame_draw *last = mergeable_draw(frame, command->primitive, first, texcoord_first);
   bool same = false;
   uint32_t state = 0;
   if (last || frame->draw_count < builder->draw_limit) {
      state = draw_state_index(builder, frame, &same);
   }
   if (last && same && last->state == state) {
      last->count += command->count;
   } else if (frame->draw_count < builder->draw_limit) {
      gx_frame_draw *draw = &frame->draws[frame->draw_count++];
      draw->primitive = command->primitive;
      draw->first = first;
      draw->count = command->count;
      draw->state = state;
      draw->texcoord_first = texcoord_first;
      note_draws(builder, frame->draw_count);
   } else {
      /* No room for a draw of its own: undo the state entry and vertices. */
      if (last && !same) {
         frame->state_count--;
         builder->state_current = false;
      }
      frame->vertex_count = first;
      frame->texcoord_count = texcoord_first;
      frame->dropped_draws++;
      note_draws(builder, frame->draw_count + frame->dropped_draws);
      builder->last_error = GX_VERTEX_SHORT;
      return;
   }
   frame->flags |= flags;
}

/* Texture coordinates serialized per vertex: the most any state uses. */
static uint32_t
frame_texcoords(const gx_frame *frame)
{
   uint32_t texcoords = 0;
   for (uint32_t i = 0; i < frame->state_count; i++) {
      if (frame->states[i].texcoords > texcoords) {
         texcoords = frame->states[i].texcoords;
      }
   }
   return texcoords;
}

static size_t
packet_size(uint32_t draws, uint32_t states, uint32_t vertices, uint32_t texcoords)
{
   return GX_PACKET_HEADER_SIZE + (size_t) draws * GX_PACKET_DRAW_SIZE +
          (size_t) states * GX_PACKET_STATE_SIZE +
          (size_t) vertices * (GX_PACKET_VERTEX_SIZE + texcoords * GX_PACKET_TEXCOORD_SIZE);
}

size_t
gx_frame_serialized_size(const gx_frame *frame)
{
   if (!frame) {
      return 0;
   }
   return packet_size(frame->draw_count, frame->state_count, frame->vertex_count,
                      frame_texcoords(frame));
}

bool
gx_frame_serialize(const gx_frame *frame, uint8_t *buffer, size_t capacity, size_t *written)
{
   if (!frame || !buffer || !written || frame->draw_count > GX_FRAME_MAX_DRAWS ||
       frame->vertex_count > GX_FRAME_MAX_VERTICES ||
       frame->state_count > GX_FRAME_MAX_STATES) {
      return false;
   }
   const uint32_t texcoords = frame_texcoords(frame);
   const size_t size = gx_frame_serialized_size(frame);
   if (capacity < size) {
      return false;
   }

   write_be32(buffer + 0, GX_PACKET_MAGIC);
   write_be32(buffer + 4, GX_PACKET_VERSION);
   write_be32(buffer + 8, frame->draw_count);
   write_be32(buffer + 12, frame->vertex_count);
   write_be32(buffer + 16, frame->flags);
   write_be32(buffer + 20, frame->state_count);
   write_be32(buffer + 24, texcoords);

   uint8_t *cursor = buffer + GX_PACKET_HEADER_SIZE;
   for (uint32_t i = 0; i < frame->draw_count; i++) {
      write_be32(cursor + 0, frame->draws[i].primitive);
      write_be32(cursor + 4, frame->draws[i].first);
      write_be32(cursor + 8, frame->draws[i].count);
      write_be32(cursor + 12, frame->draws[i].state);
      cursor += GX_PACKET_DRAW_SIZE;
   }
   for (uint32_t i = 0; i < frame->state_count; i++) {
      encode_state(&frame->states[i], cursor);
      cursor += GX_PACKET_STATE_SIZE;
   }
   /* Every vertex record has `texcoords` sets; those its draw's state does
    * not generate are zero. */
   uint8_t *const vertex_records = cursor;
   const size_t record_size = GX_PACKET_VERTEX_SIZE + texcoords * GX_PACKET_TEXCOORD_SIZE;
   for (uint32_t i = 0; i < frame->vertex_count; i++) {
      const gx_frame_vertex *v = &frame->vertices[i];
      for (unsigned c = 0; c < 4; c++) {
         write_float(cursor + c * 4u, v->position[c]);
      }
      memcpy(cursor + 16u, v->color, 4);
      memcpy(cursor + 20u, v->color1, 4);
      memset(cursor + GX_PACKET_VERTEX_SIZE, 0, record_size - GX_PACKET_VERTEX_SIZE);
      cursor += record_size;
   }
   for (uint32_t d = 0; d < frame->draw_count; d++) {
      const gx_frame_draw *draw = &frame->draws[d];
      const uint32_t sets = draw_texcoords(frame, draw);
      for (uint32_t i = 0; i < draw->count && sets > 0; i++) {
         const uint32_t vertex = draw->first + i;
         const uint64_t set = (uint64_t) draw->texcoord_first + (uint64_t) i * sets;
         if (vertex >= frame->vertex_count || set + sets > frame->texcoord_count) {
            break;
         }
         uint8_t *out = vertex_records + vertex * record_size + GX_PACKET_VERTEX_SIZE;
         for (uint32_t t = 0; t < sets; t++) {
            for (unsigned c = 0; c < 3; c++) {
               write_float(out + c * 4u, frame->texcoords[set + t][c]);
            }
            out += GX_PACKET_TEXCOORD_SIZE;
         }
      }
   }
   *written = size;
   return true;
}

bool
gx_frame_deserialize(gx_frame *frame, const uint8_t *buffer, size_t length)
{
   if (!frame || !buffer || length < GX_PACKET_HEADER_SIZE ||
       read_be32(buffer + 0) != GX_PACKET_MAGIC ||
       read_be32(buffer + 4) != GX_PACKET_VERSION) {
      return false;
   }
   const uint32_t draws = read_be32(buffer + 8);
   const uint32_t vertices = read_be32(buffer + 12);
   const uint32_t states = read_be32(buffer + 20);
   const uint32_t texcoords = read_be32(buffer + 24);
   if (draws > GX_FRAME_MAX_DRAWS || vertices > GX_FRAME_MAX_VERTICES ||
       states > GX_FRAME_MAX_STATES || texcoords > GX_FRAME_TEXCOORDS ||
       length < packet_size(draws, states, vertices, texcoords)) {
      return false;
   }

   const uint8_t *cursor = buffer + GX_PACKET_HEADER_SIZE;
   for (uint32_t i = 0; i < draws; i++) {
      const uint32_t primitive = read_be32(cursor + 0);
      const uint32_t first = read_be32(cursor + 4);
      const uint32_t count = read_be32(cursor + 8);
      const uint32_t state = read_be32(cursor + 12);
      if (primitive > GX_PRIMITIVE_POINTS || count == 0 || first > vertices ||
          count > vertices - first || state >= states) {
         return false;
      }
      frame->draws[i].primitive = primitive;
      frame->draws[i].first = first;
      frame->draws[i].count = count;
      frame->draws[i].state = state;
      cursor += GX_PACKET_DRAW_SIZE;
   }
   for (uint32_t i = 0; i < states; i++) {
      if (!decode_state(cursor, &frame->states[i]) ||
          frame->states[i].texcoords > texcoords) {
         return false;
      }
      memcpy(frame->state_records[i], cursor, GX_PACKET_STATE_SIZE);
      cursor += GX_PACKET_STATE_SIZE;
   }
   const uint8_t *const vertex_records = cursor;
   const size_t record_size = GX_PACKET_VERTEX_SIZE + texcoords * GX_PACKET_TEXCOORD_SIZE;
   for (uint32_t i = 0; i < vertices; i++) {
      gx_frame_vertex *v = &frame->vertices[i];
      for (unsigned c = 0; c < 4; c++) {
         v->position[c] = read_float(cursor + c * 4u);
      }
      memcpy(v->color, cursor + 16u, 4);
      memcpy(v->color1, cursor + 20u, 4);
      cursor += record_size;
   }
   /* Each draw keeps the sets its state generates, packed in draw order. */
   uint32_t pool = 0;
   for (uint32_t d = 0; d < draws; d++) {
      gx_frame_draw *draw = &frame->draws[d];
      const uint32_t sets = frame->states[draw->state].texcoords;
      draw->texcoord_first = pool;
      if ((uint64_t) draw->count * sets > GX_FRAME_MAX_TEXCOORD_SETS - pool) {
         return false;
      }
      for (uint32_t i = 0; i < draw->count; i++) {
         const uint8_t *in =
            vertex_records + (draw->first + i) * record_size + GX_PACKET_VERTEX_SIZE;
         for (uint32_t t = 0; t < sets; t++) {
            for (unsigned c = 0; c < 3; c++) {
               frame->texcoords[pool][c] = read_float(in + c * 4u);
            }
            in += GX_PACKET_TEXCOORD_SIZE;
            pool++;
         }
      }
   }
   frame->texcoord_count = pool;
   frame->draw_count = draws;
   frame->vertex_count = vertices;
   frame->state_count = states;
   /* EFB copies are runtime frame data, not part of the packet. */
   frame->copy_count = 0;
   frame->dropped_copies = 0;
   frame->shown_first = 0;
   frame->flags = read_be32(buffer + 16);
   frame->dropped_draws = 0;
   return true;
}
