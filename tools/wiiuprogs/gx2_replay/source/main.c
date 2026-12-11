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

/* Keep the target's packet reader standalone: the devkitPro CI job can build
 * this app without cloning the host-only gxToGx2 submodule. The wire format
 * is kept in sync with gxToGx2/include/gx/draw.h. */
#define GX_PACKET_MAGIC 0x47585031u
#define GX_PACKET_VERSION 1u
#define GX_PACKET_HEADER_SIZE 20u
#define GX_PACKET_MAX_VERTICES 64u

typedef struct replay_vertex
{
   float position[3];
   uint8_t color[4];
} replay_vertex;

typedef struct replay_packet
{
   uint32_t primitive;
   uint32_t vertex_count;
   uint32_t vertex_stride;
   replay_vertex vertices[GX_PACKET_MAX_VERTICES];
} replay_packet;

static replay_packet s_packet;

/* The first packet keeps GX viewport coordinates. The fixed shader outputs
 * clip-space position directly, so apply the 640x480 GX orthographic viewport
 * here until the renderer owns the full transform pipeline. */
#define REPLAY_VIEWPORT_WIDTH 640.0f
#define REPLAY_VIEWPORT_HEIGHT 480.0f

static uint32_t
read_be32(const uint8_t *bytes)
{
   return ((uint32_t) bytes[0] << 24) | ((uint32_t) bytes[1] << 16) |
          ((uint32_t) bytes[2] << 8) | (uint32_t) bytes[3];
}

static bool
read_float(const uint8_t *bytes, float *value)
{
   const uint32_t bits = read_be32(bytes);
   memcpy(value, &bits, sizeof(*value));
   return true;
}

static bool
load_packet(void)
{
   FILE *file = fopen("/vol/content/triangle.gxp", "rb");
   if (!file) {
      return false;
   }
   uint8_t bytes[GX_PACKET_HEADER_SIZE + GX_PACKET_MAX_VERTICES * 16u];
   const size_t length = fread(bytes, 1, sizeof(bytes), file);
   fclose(file);
   if (length < GX_PACKET_HEADER_SIZE ||
       read_be32(bytes + 0) != GX_PACKET_MAGIC ||
       read_be32(bytes + 4) != GX_PACKET_VERSION) {
      return false;
   }
   s_packet.primitive = read_be32(bytes + 8);
   s_packet.vertex_count = read_be32(bytes + 12);
   s_packet.vertex_stride = read_be32(bytes + 16);
   if (s_packet.primitive > 7u || s_packet.vertex_count > GX_PACKET_MAX_VERTICES ||
       s_packet.vertex_stride != 16u ||
       length < GX_PACKET_HEADER_SIZE + s_packet.vertex_count * 16u) {
      return false;
   }
   for (uint32_t i = 0; i < s_packet.vertex_count; i++) {
      const uint8_t *vertex = bytes + GX_PACKET_HEADER_SIZE + i * 16u;
      for (unsigned component = 0; component < 3; component++) {
         read_float(vertex + component * 4u,
                    &s_packet.vertices[i].position[component]);
      }
      memcpy(s_packet.vertices[i].color, vertex + 12u, 4);
   }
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

   for (unsigned i = 0; i < s_packet.vertex_count; i++) {
      position_data[i * 4 + 0] =
         (s_packet.vertices[i].position[0] / REPLAY_VIEWPORT_WIDTH) * 2.0f -
         1.0f;
      position_data[i * 4 + 1] =
         1.0f -
         (s_packet.vertices[i].position[1] / REPLAY_VIEWPORT_HEIGHT) * 2.0f;
      position_data[i * 4 + 2] = s_packet.vertices[i].position[2];
      position_data[i * 4 + 3] = 1.0f;
      colour_data[i * 4 + 0] = s_packet.vertices[i].color[0] / 255.0f;
      colour_data[i * 4 + 1] = s_packet.vertices[i].color[1] / 255.0f;
      colour_data[i * 4 + 2] = s_packet.vertices[i].color[2] / 255.0f;
      colour_data[i * 4 + 3] = s_packet.vertices[i].color[3] / 255.0f;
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
   if (!create_buffer(&positions, s_packet.vertex_count) ||
       !create_buffer(&colours, s_packet.vertex_count)) {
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
      GX2RSetAttributeBuffer(&positions, 0, positions.elemSize, 0);
      GX2RSetAttributeBuffer(&colours, 1, colours.elemSize, 0);
      GX2DrawEx(GX2_PRIMITIVE_MODE_TRIANGLES, s_packet.vertex_count, 0, 1);
      WHBGfxFinishRenderTV();

      WHBGfxBeginRenderDRC();
      WHBGfxClearColor(0.05f, 0.0f, 0.05f, 1.0f);
      GX2SetFetchShader(&group.fetchShader);
      GX2SetVertexShader(group.vertexShader);
      GX2SetPixelShader(group.pixelShader);
      GX2RSetAttributeBuffer(&positions, 0, positions.elemSize, 0);
      GX2RSetAttributeBuffer(&colours, 1, colours.elemSize, 0);
      GX2DrawEx(GX2_PRIMITIVE_MODE_TRIANGLES, s_packet.vertex_count, 0, 1);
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
