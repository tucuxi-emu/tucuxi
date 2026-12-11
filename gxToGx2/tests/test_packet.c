#include "test.h"

#include <string.h>

#include "gx/draw.h"

static void
put_be32(uint8_t *bytes, uint32_t value)
{
   bytes[0] = (uint8_t) (value >> 24);
   bytes[1] = (uint8_t) (value >> 16);
   bytes[2] = (uint8_t) (value >> 8);
   bytes[3] = (uint8_t) value;
}

static uint32_t
put_float(uint8_t *bytes, float value)
{
   uint32_t bits;
   memcpy(&bits, &value, sizeof(bits));
   put_be32(bytes, bits);
   return 4;
}

GX_TEST(packet_extracts_triangle)
{
   uint8_t stream[64];
   uint32_t cursor = 0;

   /* CP: VCD_LO = direct position + direct colour 0. */
   const uint8_t cp_vcd[] = { 0x08, 0x50, 0x00, 0x00, 0x22, 0x00 };
   const uint8_t cp_vat[] = { 0x08, 0x70, 0x00, 0x01, 0x60, 0x09 };
   memcpy(stream + cursor, cp_vcd, sizeof(cp_vcd));
   cursor += sizeof(cp_vcd);
   memcpy(stream + cursor, cp_vat, sizeof(cp_vat));
   cursor += sizeof(cp_vat);

   /* Primitive: triangles, VAT 0, three vertices. */
   stream[cursor++] = 0x90;
   stream[cursor++] = 0x00;
   stream[cursor++] = 0x03;

   const float positions[3][3] = {
      { 320.0f, 80.0f, 0.0f },
      { 80.0f, 400.0f, 0.0f },
      { 560.0f, 400.0f, 0.0f },
   };
   const uint8_t colours[3][4] = {
      { 255, 0, 0, 255 },
      { 0, 255, 0, 255 },
      { 0, 0, 255, 255 },
   };
   for (unsigned i = 0; i < 3; i++) {
      for (unsigned j = 0; j < 3; j++) {
         cursor += put_float(stream + cursor, positions[i][j]);
      }
      memcpy(stream + cursor, colours[i], sizeof(colours[i]));
      cursor += sizeof(colours[i]);
   }
   stream[cursor++] = 0x00; /* pad to an even command boundary */

   gx_fifo_decoder decoder;
   gx_fifo_callbacks callbacks;
   gx_packet_builder builder;
   gx_draw_packet packet;

   memset(&callbacks, 0, sizeof(callbacks));
   GX_CHECK(gx_fifo_decoder_init(&decoder, &callbacks));
   GX_CHECK(gx_packet_builder_init(&builder, &decoder, &packet));
   callbacks.user = &builder;
   callbacks.on_primitive = gx_packet_builder_on_primitive;
   // Reinitialize with callbacks now that the builder is bound.
   GX_CHECK(gx_fifo_decoder_init(&decoder, &callbacks));
   GX_CHECK(gx_packet_builder_init(&builder, &decoder, &packet));

   GX_CHECK(gx_fifo_decode(&decoder, stream, cursor) == GX_FIFO_OK);
   GX_CHECK(!builder.failed);
   GX_CHECK(packet.primitive == GX_PRIMITIVE_TRIANGLES);
   GX_CHECK(packet.vertex_count == 3u);
   GX_CHECK(packet.vertex_stride == 16u);
   GX_CHECK(packet.vertices[0].position[0] == 320.0f);
   GX_CHECK(packet.vertices[1].position[1] == 400.0f);
   GX_CHECK(packet.vertices[2].color[2] == 255u);
}

GX_TEST(packet_rejects_unsupported_primitive)
{
   uint8_t stream[] = {
      0x08, 0x50, 0x00, 0x00, 0x22, 0x00,
      0x08, 0x70, 0x00, 0x01, 0x60, 0x09,
      0x88, 0x00, 0x00,
   };
   gx_fifo_decoder decoder;
   gx_fifo_callbacks callbacks;
   gx_packet_builder builder;
   gx_draw_packet packet;

   memset(&callbacks, 0, sizeof(callbacks));
   GX_CHECK(gx_fifo_decoder_init(&decoder, &callbacks));
   GX_CHECK(gx_packet_builder_init(&builder, &decoder, &packet));
   callbacks.user = &builder;
   callbacks.on_primitive = gx_packet_builder_on_primitive;
   GX_CHECK(gx_fifo_decoder_init(&decoder, &callbacks));

   GX_CHECK(gx_fifo_decode(&decoder, stream, sizeof(stream)) == GX_FIFO_OK);
   GX_CHECK(builder.failed);
   GX_CHECK(packet.vertex_count == 0u);
}

GX_TEST(packet_serialization_round_trip)
{
   gx_draw_packet source;
   gx_draw_packet decoded;
   uint8_t bytes[GX_PACKET_HEADER_SIZE + 3 * 16];
   size_t written = 0;

   memset(&source, 0, sizeof(source));
   source.primitive = GX_PRIMITIVE_TRIANGLES;
   source.vertex_count = 3;
   source.vertex_stride = 16;
   source.vertices[0].position[0] = 1.5f;
   source.vertices[2].position[1] = -2.0f;
   source.vertices[1].color[3] = 0x7Fu;

   GX_CHECK(gx_packet_serialize(&source, bytes, sizeof(bytes), &written));
   GX_CHECK(written == sizeof(bytes));
   GX_CHECK(gx_packet_deserialize(&decoded, bytes, written));
   GX_CHECK(decoded.primitive == source.primitive);
   GX_CHECK(decoded.vertex_count == source.vertex_count);
   GX_CHECK(decoded.vertices[0].position[0] == 1.5f);
   GX_CHECK(decoded.vertices[2].position[1] == -2.0f);
   GX_CHECK(decoded.vertices[1].color[3] == 0x7Fu);
   GX_CHECK(!gx_packet_deserialize(&decoded, bytes, GX_PACKET_HEADER_SIZE - 1));
   GX_CHECK(!gx_packet_serialize(&source, bytes, sizeof(bytes) - 1, &written));
}
