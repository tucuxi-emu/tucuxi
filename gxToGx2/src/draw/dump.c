/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "gx/dump.h"

#include <stdio.h>
#include <string.h>

static void
put_u32(uint8_t *at, uint32_t value)
{
   at[0] = (uint8_t) (value >> 24);
   at[1] = (uint8_t) (value >> 16);
   at[2] = (uint8_t) (value >> 8);
   at[3] = (uint8_t) value;
}

static void
write_bytes(gx_dump *dump, const void *bytes, size_t size)
{
   if (dump->failed || size == 0) {
      return;
   }
   if (dump->write(dump->user, bytes, size)) {
      dump->written += size;
   } else {
      dump->failed = true;
   }
}

void
gx_dump_start(gx_dump *dump)
{
   uint8_t start[GX_DUMP_START_SIZE] = "TUCUXIFD";
   put_u32(start + 8, GX_DUMP_VERSION);
   write_bytes(dump, start, sizeof(start));
}

bool
gx_dump_chunk(gx_dump *dump, const char tag[4], const gx_dump_numbers *numbers,
              const void *bytes, size_t size)
{
   if (dump->failed) {
      return false;
   }
   const void *data = bytes;
   size_t stored = size;
   uint32_t packed = 0;
   if (dump->pack && dump->scratch && size != 0) {
      /* Only worth it when it gets smaller. */
      const size_t room = dump->scratch_size < size ? dump->scratch_size : size;
      const size_t length = dump->pack(dump->user, bytes, size, dump->scratch, room);
      if (length != 0 && length < size) {
         data = dump->scratch;
         stored = length;
         packed = 1;
      }
   }
   if (dump->limit != 0 && memcmp(tag, "TEXT", 4) != 0 &&
       dump->written + GX_DUMP_HEADER_SIZE + stored > dump->limit) {
      dump->omitted++;
      return false;
   }
   uint8_t header[GX_DUMP_HEADER_SIZE];
   memcpy(header, tag, 4);
   for (unsigned i = 0; i < 6; i++) {
      put_u32(header + 4 + 4 * i, numbers ? numbers->n[i] : 0u);
   }
   put_u32(header + 28, packed);
   put_u32(header + 32, (uint32_t) size);
   put_u32(header + 36, (uint32_t) stored);
   write_bytes(dump, header, sizeof(header));
   write_bytes(dump, data, stored);
   return !dump->failed;
}

void
gx_dump_text(gx_dump *dump, const char *text)
{
   gx_dump_chunk(dump, "TEXT", NULL, text, strlen(text));
}

uint32_t
gx_dump_changed(const uint32_t *before, const uint32_t *after, uint32_t width,
                uint32_t height, uint32_t pitch, gx_dump_rect *rect)
{
   uint32_t count = 0;
   uint32_t left = width, right = 0, top = height, bottom = 0;
   for (uint32_t y = 0; y < height; y++) {
      const uint32_t *a = before + (size_t) y * pitch;
      const uint32_t *b = after + (size_t) y * pitch;
      if (memcmp(a, b, (size_t) width * sizeof(*a)) == 0) {
         continue;
      }
      for (uint32_t x = 0; x < width; x++) {
         if (a[x] != b[x]) {
            count++;
            left = x < left ? x : left;
            right = x > right ? x : right;
         }
      }
      top = y < top ? y : top;
      bottom = y;
   }
   *rect = count == 0 ? (gx_dump_rect) { 0, 0, 0, 0 }
                      : (gx_dump_rect) { left, top, right - left + 1u, bottom - top + 1u };
   return count;
}

void
gx_dump_cut(const uint32_t *pixels, uint32_t pitch, const gx_dump_rect *rect, uint32_t *out)
{
   for (uint32_t y = 0; y < rect->height; y++) {
      memcpy(out + (size_t) y * rect->width,
             pixels + (size_t) (rect->y + y) * pitch + rect->x,
             (size_t) rect->width * sizeof(*out));
   }
}

int
gx_dump_describe_state(const gx_draw_state *state, char *text, size_t size)
{
   static const char *const compare[8] = { "never", "less",    "equal",  "lequal",
                                           "greater", "nequal", "gequal", "always" };
   static const char *const cull[4] = { "none", "back", "front", "all" };
   const gx_blend_mode *blend = &state->blend;
   char mixing[32] = "off";
   if (blend->logic_op) {
      snprintf(mixing, sizeof(mixing), "logic:%u", blend->logic);
   } else if (blend->blend) {
      snprintf(mixing, sizeof(mixing), "%s:%u:%u", blend->subtract ? "subtract" : "add",
               blend->source, blend->destination);
   }
   return snprintf(
      text, size,
      "stages=%u texgens=%u channels=%u indirect=%u texcoords=%u texmaps=0x%02x cull=%s "
      "blend=%s write=%s%s depth=%s depth_write=%u alpha_test=%s:%u:%u:%s:%u dst_alpha=%s "
      "fog=%u z_texture=%u scissor=%u,%u,%u,%u line=%u point=%u",
      state->gen.tev_stages, state->gen.texgens, state->gen.color_channels,
      state->gen.indirect_stages, state->texcoords, state->texmaps,
      cull[state->gen.cull_mode & 3u], mixing, blend->color_update ? "rgb" : "",
      blend->alpha_update ? "a" : "", state->depth.test ? compare[state->depth.func & 7u] : "off",
      state->depth.update ? 1u : 0u, compare[state->alpha.comp0 & 7u], state->alpha.ref0,
      state->alpha.logic, compare[state->alpha.comp1 & 7u], state->alpha.ref1,
      state->dst_alpha.enable ? "on" : "off", (unsigned) (state->fog.c >> 21 & 7u),
      state->z_texture.op, state->scissor.x, state->scissor.y, state->scissor.width,
      state->scissor.height, state->sizes.line, state->sizes.point);
}

const char *
gx_dump_primitive_name(uint32_t primitive)
{
   static const char *const names[8] = { "quads",        "quads_2", "triangles",  "triangle_strip",
                                         "triangle_fan", "lines",   "line_strip", "points" };
   return primitive < 8u ? names[primitive] : "unknown";
}
