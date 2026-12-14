/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief GX2 replay of normalized GX frames.
 */

#include "gx/gx2_renderer.h"

#include <string.h>

#include <gx2/draw.h>
#include <gx2/enum.h>
#include <gx2/registers.h>
#include <gx2/shaders.h>
#include <gx2r/draw.h>

static GX2PrimitiveMode
primitive_mode(uint32_t primitive)
{
   switch (primitive) {
   case GX_PRIMITIVE_QUADS:
   case GX_PRIMITIVE_QUADS_2:
      return GX2_PRIMITIVE_MODE_QUADS;
   case GX_PRIMITIVE_TRIANGLE_STRIP:
      return GX2_PRIMITIVE_MODE_TRIANGLE_STRIP;
   case GX_PRIMITIVE_TRIANGLE_FAN:
      return GX2_PRIMITIVE_MODE_TRIANGLE_FAN;
   case GX_PRIMITIVE_LINES:
      return GX2_PRIMITIVE_MODE_LINES;
   case GX_PRIMITIVE_LINE_STRIP:
      return GX2_PRIMITIVE_MODE_LINE_STRIP;
   case GX_PRIMITIVE_POINTS:
      return GX2_PRIMITIVE_MODE_POINTS;
   case GX_PRIMITIVE_TRIANGLES:
   default:
      return GX2_PRIMITIVE_MODE_TRIANGLES;
   }
}

static bool
create_buffer(GX2RBuffer *buffer)
{
   memset(buffer, 0, sizeof(*buffer));
   buffer->flags = GX2R_RESOURCE_BIND_VERTEX_BUFFER | GX2R_RESOURCE_USAGE_CPU_READ |
                   GX2R_RESOURCE_USAGE_CPU_WRITE | GX2R_RESOURCE_USAGE_GPU_READ;
   buffer->elemSize = 4 * sizeof(float);
   buffer->elemCount = GX_FRAME_MAX_VERTICES;
   return GX2RCreateBuffer(buffer);
}

bool
gx2_renderer_init(gx2_renderer *renderer, const void *gsh)
{
   if (!renderer || !gsh) {
      return false;
   }
   memset(renderer, 0, sizeof(*renderer));
   if (!WHBGfxLoadGFDShaderGroup(&renderer->group, 0, gsh)) {
      return false;
   }
   if (!WHBGfxInitShaderAttribute(&renderer->group, "aPosition", 0, 0,
                                  GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32) ||
       !WHBGfxInitShaderAttribute(&renderer->group, "aColour", 1, 0,
                                  GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32) ||
       !WHBGfxInitFetchShader(&renderer->group) ||
       !create_buffer(&renderer->positions) || !create_buffer(&renderer->colours)) {
      gx2_renderer_free(renderer);
      return false;
   }
   renderer->ready = true;
   return true;
}

void
gx2_renderer_upload(gx2_renderer *renderer, const gx_frame *frame)
{
   if (!renderer || !renderer->ready) {
      return;
   }
   renderer->draw_count = 0;
   if (!frame || frame->vertex_count == 0) {
      return;
   }

   float *positions = GX2RLockBufferEx(&renderer->positions, 0);
   float *colours = GX2RLockBufferEx(&renderer->colours, 0);
   if (positions && colours) {
      for (uint32_t i = 0; i < frame->vertex_count; i++) {
         const gx_frame_vertex *v = &frame->vertices[i];
         memcpy(positions + i * 4u, v->position, sizeof(v->position));
         for (unsigned c = 0; c < 4; c++) {
            colours[i * 4u + c] = v->color[c] / 255.0f;
         }
      }
      memcpy(renderer->draws, frame->draws, frame->draw_count * sizeof(frame->draws[0]));
      renderer->draw_count = frame->draw_count;
   }
   if (positions) {
      GX2RUnlockBufferEx(&renderer->positions, 0);
   }
   if (colours) {
      GX2RUnlockBufferEx(&renderer->colours, 0);
   }
}

void
gx2_renderer_draw(gx2_renderer *renderer, const GX2ColorBuffer *target)
{
   if (!renderer || !renderer->ready || renderer->draw_count == 0 || !target) {
      return;
   }

   /* Show the EFB 4:3, centred. */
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
   GX2SetScissor((uint32_t) view_x, (uint32_t) view_y, (uint32_t) view_w, (uint32_t) view_h);

   /* Clip-space depth is [-w, w] (see gx_xf_transform_position). */
   GX2SetRasterizerClipControlEx(TRUE, TRUE, FALSE);
   GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
   GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);

   GX2SetFetchShader(&renderer->group.fetchShader);
   GX2SetVertexShader(renderer->group.vertexShader);
   GX2SetPixelShader(renderer->group.pixelShader);
   GX2RSetAttributeBuffer(&renderer->positions, 0, renderer->positions.elemSize, 0);
   GX2RSetAttributeBuffer(&renderer->colours, 1, renderer->colours.elemSize, 0);
   for (uint32_t i = 0; i < renderer->draw_count; i++) {
      const gx_frame_draw *draw = &renderer->draws[i];
      GX2DrawEx(primitive_mode(draw->primitive), draw->count, draw->first, 1);
   }
}

void
gx2_renderer_free(gx2_renderer *renderer)
{
   if (!renderer) {
      return;
   }
   if (renderer->positions.buffer) {
      GX2RDestroyBufferEx(&renderer->positions, 0);
   }
   if (renderer->colours.buffer) {
      GX2RDestroyBufferEx(&renderer->colours, 0);
   }
   WHBGfxFreeShaderGroup(&renderer->group);
   memset(renderer, 0, sizeof(*renderer));
}
