/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include "gx/vertex.h"

#include <string.h>

/* VAT A field positions (see src/decode/cp_state.c). */
#define POS_XYZ (1u << 0)
#define POS_FORMAT_F32 (4u << 1)
#define POS_FRAC_SHIFT 4
#define NRM_THREE_VECTORS (1u << 9)
#define NRM_FORMAT_S8 (1u << 10)
#define NRM_FORMAT_S16 (3u << 10)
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
   static const uint8_t rgba6666[] = {0xFC, 0x00, 0x3F}; /* red on top, alpha last */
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
      {4u << 14, 1u << 13, rgba6666, 3, {1.0f, 0.0f, 0.0f, 1.0f}},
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
   /* s8 normals carry 6 fractional bits: 127 / 64. */
   GX_CHECK(vertex.normals[0][2] == 127.0f / 64.0f);
   GX_CHECK(vertex.normals[1][0] == 127.0f / 64.0f);
   GX_CHECK(vertex.normals[2][1] == 127.0f / 64.0f);
}

GX_TEST(vertex_decode_normal_fixed_point_scales_by_format)
{
   gx_cp_state state;
   gx_vertex vertex;

   gx_cp_reset(&state);
   state.vcd_lo = VCD_NRM_DIRECT;
   state.vat[0].group0 = NRM_FORMAT_S8;
   /* s8: 64 is 1.0, -32 is -0.5. */
   const uint8_t s8[] = {0x40, 0xE0, 0x20};
   GX_CHECK(gx_vertex_decode(&state, 0, s8, sizeof(s8), &vertex) == GX_VERTEX_OK);
   GX_CHECK(vertex.normals[0][0] == 1.0f);
   GX_CHECK(vertex.normals[0][1] == -0.5f);
   GX_CHECK(vertex.normals[0][2] == 0.5f);

   /* s16: 16384 is 1.0 and -8192 is -0.5 (14 fractional bits). */
   state.vat[0].group0 = NRM_FORMAT_S16;
   const uint8_t s16[] = {0x40, 0x00, 0xE0, 0x00, 0x00, 0x00};
   GX_CHECK(gx_vertex_decode(&state, 0, s16, sizeof(s16), &vertex) == GX_VERTEX_OK);
   GX_CHECK(vertex.normals[0][0] == 1.0f);
   GX_CHECK(vertex.normals[0][1] == -0.5f);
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

/* A fake guest memory for indexed attributes: one buffer mapped at
 * FAKE_BASE. Spans that leave it are unmapped. */
#define FAKE_BASE 0x00010000u

typedef struct fake_memory
{
   uint8_t bytes[256];
   uint32_t reads; /* number of successful reads */
} fake_memory;

static
const uint8_t *
fake_read(void *user, uint32_t address, uint32_t size)
{
   fake_memory *memory = user;
   if (address < FAKE_BASE || address - FAKE_BASE > sizeof(memory->bytes) ||
       size > sizeof(memory->bytes) - (address - FAKE_BASE)) {
      return NULL;
   }
   memory->reads++;
   return &memory->bytes[address - FAKE_BASE];
}

static
void
put_be_float(uint8_t *p, float value)
{
   uint32_t bits;
   memcpy(&bits, &value, sizeof(bits));
   p[0] = (uint8_t)(bits >> 24);
   p[1] = (uint8_t)(bits >> 16);
   p[2] = (uint8_t)(bits >> 8);
   p[3] = (uint8_t)bits;
}

/* VCD sources: index8 is 2, index16 is 3. */
#define VCD_POS_INDEX8 (2u << 9)
#define VCD_NRM_INDEX8 (2u << 11)
#define VCD_CLR0_INDEX16 (3u << 13)
#define VCD_TEX0_INDEX8 (2u << 0)
#define NRM_INDEX3 (1u << 31)

GX_TEST(vertex_decode_indexed_position_and_color_from_arrays)
{
   gx_cp_state state;
   gx_vertex vertex;
   fake_memory memory;

   memset(&memory, 0, sizeof(memory));
   gx_cp_reset(&state);
   state.vcd_lo = VCD_POSMTXIDX | VCD_POS_INDEX8 | VCD_CLR0_INDEX16;
   state.vat[0].group0 = POS_XYZ | POS_FORMAT_F32 | CLR0_RGBA | CLR0_FORMAT_RGBA8888;
   /* Position array: stride 16 (12 bytes of xyz plus padding) at +0x00;
    * colour array: stride 4 at +0x80. */
   state.array_base[0] = FAKE_BASE;
   state.array_stride[0] = 16;
   state.array_base[2] = FAKE_BASE + 0x80u;
   state.array_stride[2] = 4;
   put_be_float(&memory.bytes[2 * 16 + 0], 1.5f);
   put_be_float(&memory.bytes[2 * 16 + 4], -2.0f);
   put_be_float(&memory.bytes[2 * 16 + 8], 0.25f);
   const uint8_t rgba[4] = {0x11, 0x22, 0x33, 0x44};
   memcpy(&memory.bytes[0x80 + 4 * 3], rgba, sizeof(rgba));

   /* Matrix index byte, then an 8-bit position index and a 16-bit colour
    * index, all big-endian. */
   const uint8_t bytes[] = {0x06, 0x02, 0x00, 0x03};
   GX_CHECK(gx_cp_vertex_size(&state, 0) == sizeof(bytes));
   GX_CHECK(gx_vertex_decode_indexed(&state, 0, bytes, sizeof(bytes), fake_read, &memory,
                                     &vertex) == GX_VERTEX_OK);
   GX_CHECK(vertex.matrix_index[0] == 6);
   GX_CHECK(vertex.position[0] == 1.5f);
   GX_CHECK(vertex.position[1] == -2.0f);
   GX_CHECK(vertex.position[2] == 0.25f);
   GX_CHECK(vertex.colors[0][0] == 0x11 / 255.0f);
   GX_CHECK(vertex.colors[0][3] == 0x44 / 255.0f);
   GX_CHECK(memory.reads == 2u);

   /* Without a memory accessor the old answer stands. */
   GX_CHECK(gx_vertex_decode_indexed(&state, 0, bytes, sizeof(bytes), NULL, NULL, &vertex) ==
            GX_VERTEX_INDEXED);
}

GX_TEST(vertex_decode_indexed_texcoord_keeps_fixed_point_shift)
{
   gx_cp_state state;
   gx_vertex vertex;
   fake_memory memory;

   memset(&memory, 0, sizeof(memory));
   gx_cp_reset(&state);
   state.vcd_lo = VCD_POS_DIRECT;
   state.vcd_hi = VCD_TEX0_INDEX8;
   /* Position: two u8 components. Texcoord 0: s16 st with an 8-bit shift. */
   state.vat[0].group0 = TEX0_ST | TEX0_FORMAT_S16 | (8u << TEX0_FRAC_SHIFT);
   state.array_base[4] = FAKE_BASE + 0x10u; /* texcoord 0 is CP array 4 */
   state.array_stride[4] = 4;
   /* Entry 1: s = 0x0180 (1.5), t = 0xFF00 (-1.0). */
   memory.bytes[0x14] = 0x01;
   memory.bytes[0x15] = 0x80;
   memory.bytes[0x16] = 0xFF;
   memory.bytes[0x17] = 0x00;

   const uint8_t bytes[] = {7, 9, 1};
   GX_CHECK(gx_vertex_decode_indexed(&state, 0, bytes, sizeof(bytes), fake_read, &memory,
                                     &vertex) == GX_VERTEX_OK);
   GX_CHECK(vertex.position[0] == 7.0f && vertex.position[1] == 9.0f);
   GX_CHECK(vertex.present[GX_ATTR_TEX0]);
   GX_CHECK(vertex.texcoords[0][0] == 1.5f);
   GX_CHECK(vertex.texcoords[0][1] == -1.0f);
}

GX_TEST(vertex_decode_indexed_normals_one_index_or_three)
{
   gx_cp_state state;
   gx_vertex vertex;
   fake_memory memory;

   memset(&memory, 0, sizeof(memory));
   gx_cp_reset(&state);
   state.vcd_lo = VCD_POS_DIRECT | VCD_NRM_INDEX8;
   state.vat[0].group0 = NRM_THREE_VECTORS | NRM_FORMAT_S8;
   state.array_base[1] = FAKE_BASE;
   state.array_stride[1] = 9;
   /* s8 entries: entry e holds bytes e*9 .. e*9+8 = value 10*e + position. */
   for (unsigned i = 0; i < 4 * 9; i++) {
      memory.bytes[i] = (uint8_t)(10u * (i / 9u) + i % 9u);
   }

   /* One index selects all three vectors of entry 2. */
   const uint8_t one[] = {0, 0, 2};
   GX_CHECK(gx_vertex_decode_indexed(&state, 0, one, sizeof(one), fake_read, &memory,
                                     &vertex) == GX_VERTEX_OK);
   /* s8 normals use 6 fractional bits. */
   GX_CHECK(vertex.normals[0][0] == 20.0f / 64.0f);
   GX_CHECK(vertex.normals[1][0] == 23.0f / 64.0f);
   GX_CHECK(vertex.normals[2][2] == 28.0f / 64.0f);

   /* Index-3 mode: vector n comes from n*3 bytes into its own entry. */
   state.vat[0].group0 |= NRM_INDEX3;
   const uint8_t three[] = {0, 0, 1, 3, 0};
   GX_CHECK(gx_cp_vertex_size(&state, 0) == sizeof(three));
   GX_CHECK(gx_vertex_decode_indexed(&state, 0, three, sizeof(three), fake_read, &memory,
                                     &vertex) == GX_VERTEX_OK);
   GX_CHECK(vertex.normals[0][0] == 10.0f / 64.0f); /* entry 1, bytes 0-2 */
   GX_CHECK(vertex.normals[1][0] == 33.0f / 64.0f); /* entry 3, bytes 3-5 */
   GX_CHECK(vertex.normals[2][2] == 8.0f / 64.0f);  /* entry 0, bytes 6-8 */
}

GX_TEST(vertex_format_is_built_again_only_when_its_registers_change)
{
   gx_cp_state state;
   gx_vertex_format format;
   gx_vertex vertex;

   memset(&format, 0, sizeof(format));
   gx_cp_reset(&state);
   state.vcd_lo = VCD_POS_DIRECT;
   state.vat[0].group0 = POS_XYZ | POS_FORMAT_F32;
   GX_CHECK(gx_vertex_format_update(&format, &state, 0));
   GX_CHECK(!gx_vertex_format_update(&format, &state, 0));
   GX_CHECK(format.size == 12u && format.count == 1u);
   GX_CHECK(format.attribute[0] == GX_ATTR_POS);

   /* Another VAT, a register of this one, and each VCD register. */
   GX_CHECK(gx_vertex_format_update(&format, &state, 1));
   GX_CHECK(format.size == 2u); /* two u8 components */
   GX_CHECK(gx_vertex_format_update(&format, &state, 0));
   state.vat[0].group1 = 1u;
   GX_CHECK(gx_vertex_format_update(&format, &state, 0));
   state.vat[0].group2 = 1u;
   GX_CHECK(gx_vertex_format_update(&format, &state, 0));
   state.vcd_hi = VCD_TEX0_INDEX8;
   GX_CHECK(gx_vertex_format_update(&format, &state, 0));
   GX_CHECK(format.size == 13u && format.count == 2u);
   state.vcd_hi = 0;
   state.vcd_lo |= 1u; /* a matrix index in front */
   GX_CHECK(gx_vertex_format_update(&format, &state, 0));
   GX_CHECK(format.size == 13u && format.attribute[0] == GX_ATTR_POSMTXIDX);

   uint8_t bytes[13] = { 0x1E };
   put_be_float(&bytes[1], 2.5f);
   GX_CHECK(gx_vertex_decode_format(&format, &state, 0, bytes, sizeof(bytes), NULL, NULL,
                                    &vertex) == GX_VERTEX_OK);
   GX_CHECK(vertex.matrix_index[0] == 0x1E && vertex.position[0] == 2.5f);

   GX_CHECK(!gx_vertex_format_update(&format, &state, GX_VAT_COUNT));
   GX_CHECK(!gx_vertex_format_update(NULL, &state, 0));
   GX_CHECK(gx_vertex_decode_format(NULL, &state, 0, bytes, sizeof(bytes), NULL, NULL,
                                    &vertex) == GX_VERTEX_INVALID_ARGUMENT);
}

GX_TEST(vertex_decode_indexed_reports_unmapped_and_short_vertices)
{
   gx_cp_state state;
   gx_vertex vertex;
   fake_memory memory;

   memset(&memory, 0, sizeof(memory));
   gx_cp_reset(&state);
   state.vcd_lo = 3u << 9; /* position index16 */
   state.vat[0].group0 = POS_XYZ | POS_FORMAT_F32;
   state.array_base[0] = FAKE_BASE;
   state.array_stride[0] = 12;

   /* Entry 21 starts at +252: its 12 bytes run off the end of the buffer. */
   const uint8_t past_end[] = {0x00, 21};
   GX_CHECK(gx_vertex_decode_indexed(&state, 0, past_end, sizeof(past_end), fake_read,
                                     &memory, &vertex) == GX_VERTEX_UNMAPPED);
   const uint8_t inside[] = {0x00, 20};
   GX_CHECK(gx_vertex_decode_indexed(&state, 0, inside, sizeof(inside), fake_read, &memory,
                                     &vertex) == GX_VERTEX_OK);
   /* The index itself must be present in the vertex. */
   GX_CHECK(gx_vertex_decode_indexed(&state, 0, inside, 1, fake_read, &memory, &vertex) ==
            GX_VERTEX_SHORT);
}
