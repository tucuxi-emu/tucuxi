/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <gfd.h>
#include <gx2/draw.h>
#include <gx2/shaders.h>
#include <gx2/mem.h>
#include <gx2/registers.h>
#include <gx2r/draw.h>
#include <gx2r/buffer.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <whb/proc.h>
#include <whb/gfx.h>
#include <whb/log.h>
#include <whb/log_udp.h>

#include <coreinit/debug.h>

/* Keep the target's packet reader standalone, so this app does not depend on
 * the gxToGx2 library. The wire format
 * (packet version 3) is kept in sync with gxToGx2/include/gx/draw.h:
 *
 *   header   magic 'GXP1', version 3, draw count, vertex count, flags,
 *            state count, texture coordinates per vertex  (28 bytes)
 *   draws    primitive, first vertex, vertex count, state   (16 bytes each)
 *   states   one draw state record each                    (684 bytes each)
 *   vertices clip x, y, z, w as floats, RGBA8, then s, t, q floats for
 *            each texture coordinate          (20 + 12 * coordinates each)
 *
 * This fixed-shader replay draws vertex colours only, so it skips the states
 * and the texture coordinates.
 */
#define GX_PACKET_MAGIC 0x47585031u
#define GX_PACKET_VERSION 3u
#define GX_PACKET_HEADER_SIZE 28u
#define GX_PACKET_DRAW_SIZE 16u
#define GX_PACKET_STATE_SIZE 684u
#define GX_PACKET_VERTEX_SIZE 20u
#define GX_PACKET_TEXCOORD_SIZE 12u
#define GX_PACKET_MAX_TEXCOORDS 8u
#define REPLAY_MAX_DRAWS 64u
#define REPLAY_MAX_VERTICES 1024u

/* GX primitive codes (bits 6-3 of the GX draw command). */
enum {
   GX_PRIM_QUADS = 0,
   GX_PRIM_QUADS_2,
   GX_PRIM_TRIANGLES,
   GX_PRIM_TRIANGLE_STRIP,
   GX_PRIM_TRIANGLE_FAN,
   GX_PRIM_LINES,
   GX_PRIM_LINE_STRIP,
   GX_PRIM_POINTS
};

typedef struct replay_draw
{
   uint32_t primitive;
   uint32_t first;
   uint32_t count;
} replay_draw;

typedef struct replay_frame
{
   uint32_t draw_count;
   uint32_t vertex_count;
   replay_draw draws[REPLAY_MAX_DRAWS];
   float positions[REPLAY_MAX_VERTICES][4];
   uint8_t colours[REPLAY_MAX_VERTICES][4];
} replay_frame;

static replay_frame s_frame;

static uint32_t
read_be32(const uint8_t *bytes)
{
   return ((uint32_t) bytes[0] << 24) | ((uint32_t) bytes[1] << 16) |
          ((uint32_t) bytes[2] << 8) | (uint32_t) bytes[3];
}

static float
read_float(const uint8_t *bytes)
{
   const uint32_t bits = read_be32(bytes);
   float value;
   memcpy(&value, &bits, sizeof(value));
   return value;
}

static GX2PrimitiveMode
primitive_mode(uint32_t primitive)
{
   switch (primitive) {
   case GX_PRIM_QUADS:
   case GX_PRIM_QUADS_2:
      return GX2_PRIMITIVE_MODE_QUADS;
   case GX_PRIM_TRIANGLE_STRIP:
      return GX2_PRIMITIVE_MODE_TRIANGLE_STRIP;
   case GX_PRIM_TRIANGLE_FAN:
      return GX2_PRIMITIVE_MODE_TRIANGLE_FAN;
   case GX_PRIM_LINES:
      return GX2_PRIMITIVE_MODE_LINES;
   case GX_PRIM_LINE_STRIP:
      return GX2_PRIMITIVE_MODE_LINE_STRIP;
   case GX_PRIM_POINTS:
      return GX2_PRIMITIVE_MODE_POINTS;
   default:
      return GX2_PRIMITIVE_MODE_TRIANGLES;
   }
}

static bool
load_packet(void)
{
   static uint8_t bytes[GX_PACKET_HEADER_SIZE + REPLAY_MAX_DRAWS * GX_PACKET_DRAW_SIZE +
                        REPLAY_MAX_DRAWS * GX_PACKET_STATE_SIZE +
                        REPLAY_MAX_VERTICES * (GX_PACKET_VERTEX_SIZE +
                                               GX_PACKET_MAX_TEXCOORDS *
                                                  GX_PACKET_TEXCOORD_SIZE)];
   FILE *file = fopen("/vol/content/triangle.gxp", "rb");
   if (!file) {
      return false;
   }
   const size_t length = fread(bytes, 1, sizeof(bytes), file);
   fclose(file);
   if (length < GX_PACKET_HEADER_SIZE ||
       read_be32(bytes + 0) != GX_PACKET_MAGIC ||
       read_be32(bytes + 4) != GX_PACKET_VERSION) {
      return false;
   }
   const uint32_t draws = read_be32(bytes + 8);
   const uint32_t vertices = read_be32(bytes + 12);
   const uint32_t states = read_be32(bytes + 20);
   const uint32_t texcoords = read_be32(bytes + 24);
   const uint32_t vertex_size = GX_PACKET_VERTEX_SIZE + texcoords * GX_PACKET_TEXCOORD_SIZE;
   if (draws == 0 || draws > REPLAY_MAX_DRAWS || vertices > REPLAY_MAX_VERTICES ||
       states > REPLAY_MAX_DRAWS || texcoords > GX_PACKET_MAX_TEXCOORDS ||
       length < GX_PACKET_HEADER_SIZE + draws * GX_PACKET_DRAW_SIZE +
                   states * GX_PACKET_STATE_SIZE + vertices * vertex_size) {
      return false;
   }
   const uint8_t *cursor = bytes + GX_PACKET_HEADER_SIZE;
   for (uint32_t i = 0; i < draws; i++) {
      replay_draw *draw = &s_frame.draws[i];
      draw->primitive = read_be32(cursor + 0);
      draw->first = read_be32(cursor + 4);
      draw->count = read_be32(cursor + 8);
      if (draw->primitive > GX_PRIM_POINTS || draw->count == 0 ||
          draw->first > vertices || draw->count > vertices - draw->first ||
          read_be32(cursor + 12) >= states) {
         return false;
      }
      cursor += GX_PACKET_DRAW_SIZE;
   }
   cursor += states * GX_PACKET_STATE_SIZE;
   for (uint32_t i = 0; i < vertices; i++) {
      for (unsigned c = 0; c < 4; c++) {
         s_frame.positions[i][c] = read_float(cursor + c * 4u);
      }
      memcpy(s_frame.colours[i], cursor + 16u, 4);
      cursor += vertex_size;
   }
   s_frame.draw_count = draws;
   s_frame.vertex_count = vertices;
   return true;
}

static bool
load_shader_group(WHBGfxShaderGroup *group)
{
   FILE *file = fopen("/vol/content/pos_col_shader.gsh", "rb");
   if (!file) {
      return false;
   }
   if (fseek(file, 0, SEEK_END) != 0) {
      fclose(file);
      return false;
   }
   const long length = ftell(file);
   if (length <= 0 || fseek(file, 0, SEEK_SET) != 0) {
      fclose(file);
      return false;
   }

   void *data = malloc((size_t) length);
   if (!data) {
      fclose(file);
      return false;
   }
   const bool read_ok = fread(data, 1, (size_t) length, file) == (size_t) length;
   fclose(file);
   if (!read_ok) {
      free(data);
      return false;
   }

   const bool loaded = WHBGfxLoadGFDShaderGroup(group, 0, data);
   free(data);
   if (!loaded) {
      return false;
   }

   if (!WHBGfxInitShaderAttribute(group, "aPosition", 0, 0,
                                  GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32) ||
       !WHBGfxInitShaderAttribute(group, "aColour", 1, 0,
                                  GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32) ||
       !WHBGfxInitFetchShader(group)) {
      WHBGfxFreeShaderGroup(group);
      return false;
   }
   return true;
}

static void
fill_buffers(GX2RBuffer *positions, GX2RBuffer *colours)
{
   float *position_data = GX2RLockBufferEx(positions, 0);
   float *colour_data = GX2RLockBufferEx(colours, 0);
   if (!position_data || !colour_data) {
      if (position_data) {
         GX2RUnlockBufferEx(positions, 0);
      }
      if (colour_data) {
         GX2RUnlockBufferEx(colours, 0);
      }
      return;
   }

   for (unsigned i = 0; i < s_frame.vertex_count; i++) {
      memcpy(position_data + i * 4, s_frame.positions[i], sizeof(s_frame.positions[i]));
      for (unsigned c = 0; c < 4; c++) {
         colour_data[i * 4 + c] = s_frame.colours[i][c] / 255.0f;
      }
   }

   GX2RUnlockBufferEx(positions, 0);
   GX2RUnlockBufferEx(colours, 0);
}

static bool
create_buffer(GX2RBuffer *buffer, uint32_t count)
{
   memset(buffer, 0, sizeof(*buffer));
   buffer->flags = GX2R_RESOURCE_BIND_VERTEX_BUFFER |
                   GX2R_RESOURCE_USAGE_CPU_READ |
                   GX2R_RESOURCE_USAGE_CPU_WRITE |
                   GX2R_RESOURCE_USAGE_GPU_READ;
   buffer->elemSize = 4 * sizeof(float);
   buffer->elemCount = count;
   GX2RCreateBuffer(buffer);
   return true;
}

/* Draw the frame into the current target: the 640x528 EFB shown 4:3,
 * centred, with GX's clip-space depth range [-w, w]. */
static void
draw_frame(GX2RBuffer *positions, GX2RBuffer *colours, const GX2ColorBuffer *target)
{
   const float width = (float) target->surface.width;
   const float height = (float) target->surface.height;
   float view_w = height * 4.0f / 3.0f;
   float view_h = height;
   if (view_w > width) {
      view_w = width;
      view_h = width * 3.0f / 4.0f;
   }
   const float view_x = (width - view_w) * 0.5f;
   const float view_y = (height - view_h) * 0.5f;
   GX2SetViewport(view_x, view_y, view_w, view_h, 0.0f, 1.0f);
   GX2SetScissor((uint32_t) view_x, (uint32_t) view_y, (uint32_t) view_w,
                 (uint32_t) view_h);
   GX2SetRasterizerClipControlEx(TRUE, TRUE, FALSE);
   GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
   GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
   GX2RSetAttributeBuffer(positions, 0, positions->elemSize, 0);
   GX2RSetAttributeBuffer(colours, 1, colours->elemSize, 0);
   for (uint32_t i = 0; i < s_frame.draw_count; i++) {
      const replay_draw *draw = &s_frame.draws[i];
      GX2DrawEx(primitive_mode(draw->primitive), draw->count, draw->first, 1);
   }
}

int
main(int argc, char **argv)
{
   (void) argc;
   (void) argv;

   WHBLogUdpInit();
   WHBProcInit();
   WHBGfxInit();

   if (!load_packet()) {
      OSFatal("gx2_replay: failed to load triangle.gxp");
   }

   WHBGfxShaderGroup group = { 0 };
   if (!load_shader_group(&group)) {
      OSFatal("gx2_replay: failed to load shader group");
   }

   GX2RBuffer positions;
   GX2RBuffer colours;
   if (!create_buffer(&positions, s_frame.vertex_count) ||
       !create_buffer(&colours, s_frame.vertex_count)) {
      OSFatal("gx2_replay: failed to create vertex buffers");
   }
   fill_buffers(&positions, &colours);

   while (WHBProcIsRunning()) {
      WHBGfxBeginRender();

      WHBGfxBeginRenderTV();
      WHBGfxClearColor(0.0f, 0.0f, 0.05f, 1.0f);
      GX2SetFetchShader(&group.fetchShader);
      GX2SetVertexShader(group.vertexShader);
      GX2SetPixelShader(group.pixelShader);
      draw_frame(&positions, &colours, WHBGfxGetTVColourBuffer());
      WHBGfxFinishRenderTV();

      WHBGfxBeginRenderDRC();
      WHBGfxClearColor(0.05f, 0.0f, 0.05f, 1.0f);
      GX2SetFetchShader(&group.fetchShader);
      GX2SetVertexShader(group.vertexShader);
      GX2SetPixelShader(group.pixelShader);
      draw_frame(&positions, &colours, WHBGfxGetDRCColourBuffer());
      WHBGfxFinishRenderDRC();

      WHBGfxFinishRender();
   }

   GX2RDestroyBufferEx(&positions, 0);
   GX2RDestroyBufferEx(&colours, 0);
   WHBGfxFreeShaderGroup(&group);
   WHBGfxShutdown();
   WHBProcShutdown();
   WHBLogUdpDeinit();
   return 0;
}
