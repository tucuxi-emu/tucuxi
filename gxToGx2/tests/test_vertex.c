#include "test.h"

#include "gx/vertex.h"

#include <string.h>

/* VAT A field positions (see src/decode/cp_state.c). */
#define POS_XYZ (1u << 0)
#define POS_FORMAT_F32 (4u << 1)
#define POS_FRAC_SHIFT 4
#define NRM_THREE_VECTORS (1u << 9)
#define NRM_FORMAT_S8 (1u << 10)
#define CLR0_RGBA (1u << 13)
#define CLR0_FORMAT_RGBA8888 (5u << 14)
#define TEX0_ST (1u << 21)
#define TEX0_FORMAT_S16 (3u << 22)
#define TEX0_FRAC_SHIFT 25
#define BYTE_DEQUANT (1u << 30)

/* VAT B: texcoord 1 elements/format at bits 0 and 1. */
#define TEX1_U8 0u

/* VCD_LO sources: direct is 1. */
#define VCD_POS_DIRECT (1u << 9)
#define VCD_NRM_DIRECT (1u << 11)
#define VCD_CLR0_DIRECT (1u << 13)
#define VCD_POSMTXIDX (1u << 0)

/* VCD_HI sources: direct texcoords. */
#define VCD_TEX_DIRECT(n) (1u << (2 * (n)))

static
float
be_float(const uint8_t *p)
{
   uint32_t bits = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                   ((uint32_t)p[2] << 8) | p[3];
   float value;

   memcpy(&value, &bits, sizeof(value));
   return value;
}

GX_TEST(vertex_decode_float_xyz_position)
{
   gx_cp_state state;

   gx_cp_reset(&state);
   state.vcd_lo = VCD_POS_DIRECT;
   state.vat[0].group0 = POS_XYZ | POS_FORMAT_F32;

   /* (1.0, -2.0, 0.5) in big-endian IEEE 754. */
   const uint8_t bytes[] = {0x3F, 0x80, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00,
                            0x3F, 0x00, 0x00, 0x00};
   gx_vertex vertex;

   GX_CHECK(gx_vertex_decode(&state, 0, bytes, sizeof(bytes), &vertex) == GX_VERTEX_OK);
   GX_CHECK(vertex.position[0] == 1.0f);
   GX_CHECK(vertex.position[1] == -2.0f);
   GX_CHECK(vertex.position[2] == 0.5f);
   GX_CHECK(vertex.present[GX_ATTR_POS]);
   GX_CHECK(!vertex.present[GX_ATTR_CLR0]);
   GX_CHECK(be_float(bytes) == 1.0f);
}

GX_TEST(vertex_decode_unsigned_bytes_scale_only_with_dequantize)
{
   gx_cp_state state;
   gx_vertex vertex;

   gx_cp_reset(&state);
   state.vcd_lo = VCD_POS_DIRECT;
   state.vat[0].group0 = POS_XYZ | (1u << POS_FRAC_SHIFT);

   const uint8_t bytes[] = {1, 2, 3};

   /* Without byte dequantize the shift does not apply to u8 components. */
   GX_CHECK(gx_vertex_decode(&state, 0, bytes, sizeof(bytes), &vertex) == GX_VERTEX_OK);
   GX_CHECK(vertex.position[0] == 1.0f && vertex.position[1] == 2.0f &&
            vertex.position[2] == 3.0f);

   state.vat[0].group0 |= BYTE_DEQUANT;
   GX_CHECK(gx_vertex_decode(&state, 0, bytes, sizeof(bytes), &vertex) == GX_VERTEX_OK);
   GX_CHECK(vertex.position[0] == 0.5f && vertex.position[1] == 1.0f &&
            vertex.position[2] == 1.5f);
}

GX_TEST(vertex_decode_signed_short_xy_fixed_point)
{
   gx_cp_state state;
   gx_vertex vertex;

   gx_cp_reset(&state);
   /* Two s16 components, shift 2: integer units are quarters. */
   state.vcd_lo = VCD_POS_DIRECT;
   state.vat[0].group0 = (3u << 1) | (2u << POS_FRAC_SHIFT);

   /* -256 and 1024 as big-endian s16. */
   const uint8_t bytes[] = {0xFF, 0x00, 0x04, 0x00};

   GX_CHECK(gx_vertex_decode(&state, 0, bytes, sizeof(bytes), &vertex) == GX_VERTEX_OK);
   GX_CHECK(vertex.position[0] == -64.0f);
   GX_CHECK(vertex.position[1] == 256.0f);
   GX_CHECK(vertex.position[2] == 0.0f);
}

GX_TEST(vertex_decode_full_direct_vertex)
{
   gx_cp_state state;
   gx_vertex vertex;

   gx_cp_reset(&state);
   /* Matrix index, float xyz position, RGBA8 color, s16 st texcoord 0 and
    * a u8 texcoord 1, in hardware order. */
   state.vcd_lo = VCD_POSMTXIDX | VCD_POS_DIRECT | VCD_CLR0_DIRECT;
   state.vcd_hi = VCD_TEX_DIRECT(0) | VCD_TEX_DIRECT(1);
   state.vat[0].group0 = POS_XYZ | POS_FORMAT_F32 | CLR0_RGBA | CLR0_FORMAT_RGBA8888 |
                         TEX0_ST | TEX0_FORMAT_S16 | (3u << TEX0_FRAC_SHIFT);
   state.vat[0].group1 = TEX1_U8;

   const uint8_t bytes[] = {
      0x05,                                           /* position matrix index */
      0x3F, 0x80, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00, /* x = 1, y = -2 */
      0x3F, 0x00, 0x00, 0x00,                         /* z = 0.5 */
      0x10, 0x20, 0x30, 0xFF,                         /* RGBA8 color */
      0x01, 0x00, 0x80, 0x00,                         /* s16 st, shift 3 */
      0x05,                                           /* texcoord 1 s */
   };

   GX_CHECK(gx_vertex_decode(&state, 0, bytes, sizeof(bytes), &vertex) == GX_VERTEX_OK);
   GX_CHECK(gx_cp_vertex_size(&state, 0) == sizeof(bytes));
   GX_CHECK(vertex.matrix_index[GX_ATTR_POSMTXIDX] == 5);
   GX_CHECK(vertex.present[GX_ATTR_POSMTXIDX]);
   GX_CHECK(vertex.position[2] == 0.5f);
   GX_CHECK(vertex.colors[0][0] == 16.0f / 255.0f);
   GX_CHECK(vertex.colors[0][3] == 1.0f);
   GX_CHECK(!vertex.present[GX_ATTR_CLR1]);
   GX_CHECK(vertex.texcoords[0][0] == 32.0f);
   GX_CHECK(vertex.texcoords[0][1] == -4096.0f);
   GX_CHECK(vertex.texcoords[1][0] == 5.0f);
   GX_CHECK(vertex.texcoords[1][1] == 0.0f);
   GX_CHECK(!vertex.present[GX_ATTR_TEX2]);
}

GX_TEST(vertex_decode_color_formats)
{
   static const uint8_t rgb565[] = {0xF8, 0x00};
   static const uint8_t rgb888[] = {0x00, 0xFF, 0x00};
   static const uint8_t rgb888x[] = {0x00, 0x00, 0xFF, 0x7F};
   static const uint8_t rgba4444[] = {0x0F, 0x00};
   static const uint8_t rgba6666[] = {0xFC, 0x00, 0x00};
   static const uint8_t rgba8888[] = {0x80, 0x40, 0x20, 0x10};
   static const struct
   {
      uint32_t format;   /* VAT A color 0 format field, already shifted. */
      uint32_t elements; /* VAT A color 0 component-count bit. */
      const uint8_t *bytes;
      uint32_t length;
      float rgba[4];
   } cases[] = {
      {0, 0, rgb565, 2, {1.0f, 0.0f, 0.0f, 1.0f}},
      {1u << 14, 0, rgb888, 3, {0.0f, 1.0f, 0.0f, 1.0f}},
      {2u << 14, 0, rgb888x, 4, {0.0f, 0.0f, 1.0f, 1.0f}},
      {3u << 14, 1u << 13, rgba4444, 2, {0.0f, 1.0f, 0.0f, 0.0f}},
      {4u << 14, 1u << 13, rgba6666, 3, {0.0f, 0.0f, 0.0f, 1.0f}},
      {5u << 14, 1u << 13, rgba8888, 4,
       {128.0f / 255.0f, 64.0f / 255.0f, 32.0f / 255.0f, 16.0f / 255.0f}},
   };

   for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      gx_cp_state state;
      gx_vertex vertex;

      gx_cp_reset(&state);
      state.vcd_lo = VCD_POS_DIRECT | VCD_CLR0_DIRECT;
      state.vat[0].group0 = POS_XYZ | POS_FORMAT_F32 | cases[i].format | cases[i].elements;

      /* Position first, then the color under test. */
      uint8_t bytes[16];
      const uint8_t zero_xyz[12] = {0};

      memcpy(bytes, zero_xyz, 12);
      memcpy(&bytes[12], cases[i].bytes, cases[i].length);
      GX_CHECK(gx_vertex_decode(&state, 0, bytes, 12 + cases[i].length, &vertex) ==
               GX_VERTEX_OK);
      for (unsigned c = 0; c < 4; c++) {
         GX_CHECK(vertex.colors[0][c] == cases[i].rgba[c]);
      }
   }
}

GX_TEST(vertex_decode_normal_binormal_tangent)
{
   gx_cp_state state;
   gx_vertex vertex;

   gx_cp_reset(&state);
   state.vcd_lo = VCD_NRM_DIRECT;
   state.vat[0].group0 = NRM_THREE_VECTORS | NRM_FORMAT_S8;

   /* Normal, tangent and binormal as three s8 xyz vectors. */
   const uint8_t bytes[] = {0, 0, 127,   127, 0, 0,   0, 127, 0};

   GX_CHECK(gx_vertex_decode(&state, 0, bytes, sizeof(bytes), &vertex) == GX_VERTEX_OK);
   GX_CHECK(vertex.normals[0][2] == 127.0f);
   GX_CHECK(vertex.normals[1][0] == 127.0f);
   GX_CHECK(vertex.normals[2][1] == 127.0f);
}

GX_TEST(vertex_decode_reports_errors)
{
   gx_cp_state state;
   gx_vertex vertex;
   const uint8_t bytes[12] = {0};

   gx_cp_reset(&state);
   GX_CHECK(gx_vertex_decode(NULL, 0, bytes, sizeof(bytes), &vertex) ==
             GX_VERTEX_INVALID_ARGUMENT);
   GX_CHECK(gx_vertex_decode(&state, GX_VAT_COUNT, bytes, sizeof(bytes), &vertex) ==
             GX_VERTEX_INVALID_ARGUMENT);
   GX_CHECK(gx_vertex_decode(&state, 0, bytes, sizeof(bytes), NULL) ==
             GX_VERTEX_INVALID_ARGUMENT);
   GX_CHECK(gx_vertex_decode(&state, 0, NULL, 1, &vertex) == GX_VERTEX_INVALID_ARGUMENT);

   /* Float xyz needs twelve bytes. */
   state.vcd_lo = VCD_POS_DIRECT;
   state.vat[0].group0 = POS_XYZ | POS_FORMAT_F32;
   GX_CHECK(gx_vertex_decode(&state, 0, bytes, 11, &vertex) == GX_VERTEX_SHORT);

   /* A 16-bit position index names a guest array entry instead. */
   state.vcd_lo = 3u << 9;
   GX_CHECK(gx_vertex_decode(&state, 0, bytes, sizeof(bytes), &vertex) == GX_VERTEX_INDEXED);

   /* Color format 6 is undefined on hardware. */
   state.vcd_lo = VCD_POS_DIRECT | VCD_CLR0_DIRECT;
   state.vat[0].group0 = POS_XYZ | POS_FORMAT_F32 | (6u << 14);
   GX_CHECK(gx_vertex_decode(&state, 0, bytes, sizeof(bytes), &vertex) ==
             GX_VERTEX_BAD_FORMAT);
}

GX_TEST(vertex_array_entry_sizes)
{
   gx_cp_state state;

   gx_cp_reset(&state);
   state.vcd_lo = VCD_POS_DIRECT | VCD_NRM_DIRECT | VCD_CLR0_DIRECT;
   state.vcd_hi = VCD_TEX_DIRECT(0);
   state.vat[0].group0 = POS_XYZ | POS_FORMAT_F32 | NRM_FORMAT_S8 | CLR0_RGBA |
                         CLR0_FORMAT_RGBA8888 | TEX0_ST | TEX0_FORMAT_S16;

   GX_CHECK(gx_vertex_array_entry_size(&state, 0, GX_ATTR_POS) == 12);
   GX_CHECK(gx_vertex_array_entry_size(&state, 0, GX_ATTR_NRM) == 3);
   GX_CHECK(gx_vertex_array_entry_size(&state, 0, GX_ATTR_CLR0) == 4);
   GX_CHECK(gx_vertex_array_entry_size(&state, 0, GX_ATTR_TEX0) == 4);

   /* Matrix indices and absent attributes have no array. */
   GX_CHECK(gx_vertex_array_entry_size(&state, 0, GX_ATTR_POSMTXIDX) == 0);
   GX_CHECK(gx_vertex_array_entry_size(&state, 0, GX_ATTR_TEX5) == 0);
}
