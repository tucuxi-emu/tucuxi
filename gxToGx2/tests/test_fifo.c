/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include "gx/fifo.h"

#include <string.h>

/* Counting sink for every callback plus the last values seen. */
typedef struct sink
{
   gx_fifo_decoder *decoder;
   uint32_t cp_count;
   uint32_t last_cp_command;
   uint32_t last_cp_value;
   uint32_t xf_count;
   uint16_t last_xf_address;
   unsigned last_xf_values;
   uint32_t indexed_count;
   gx_indexed_array last_array;
   uint32_t last_index;
   uint16_t last_indexed_address;
   unsigned last_indexed_count;
   uint32_t bp_count;
   uint32_t last_bp_command;
   uint32_t last_bp_value;
   uint32_t primitive_count;
   gx_primitive_command last_primitive;
   uint32_t list_count;
   uint32_t last_list_address;
   uint32_t last_list_size;
   gx_list_action list_action;
   uint32_t misc_count;
   uint8_t last_misc;
   uint32_t unknown_count;
   uint8_t last_unknown;
   /* Nested bytes fed back from on_display_list, or NULL to ignore lists. */
   const uint8_t *nested;
   uint32_t nested_length;
   gx_fifo_status nested_status;
} sink;

static
void
on_cp(void *user, uint8_t command, uint32_t value)
{
   sink *s = user;
   s->cp_count++;
   s->last_cp_command = command;
   s->last_cp_value = value;
}

static
void
on_xf(void *user, uint16_t address, const uint8_t *values, unsigned count)
{
   sink *s = user;
   s->xf_count++;
   s->last_xf_address = address;
   s->last_xf_values = count;
   GX_CHECK(values != NULL || count == 0);
}

static
void
on_indexed_xf(void *user,
              gx_indexed_array array,
              uint32_t index,
              uint16_t address,
              unsigned count)
{
   sink *s = user;
   s->indexed_count++;
   s->last_array = array;
   s->last_index = index;
   s->last_indexed_address = address;
   s->last_indexed_count = count;
}

static
void
on_bp(void *user, uint8_t command, uint32_t value)
{
   sink *s = user;
   s->bp_count++;
   s->last_bp_command = command;
   s->last_bp_value = value;
}

static
void
on_primitive(void *user, const gx_primitive_command *command, const uint8_t *vertices)
{
   sink *s = user;
   s->primitive_count++;
   s->last_primitive = *command;
   GX_CHECK(vertices != NULL);
}

static
gx_list_action
on_display_list(void *user, gx_fifo_decoder *decoder, uint32_t address, uint32_t size)
{
   sink *s = user;
   s->list_count++;
   s->last_list_address = address;
   s->last_list_size = size;
   if (s->nested != NULL) {
      const gx_fifo_status status =
         gx_fifo_decode_list(decoder, s->nested, s->nested_length);
      /* Keep the innermost failure; outer levels finish normally. */
      if (status != GX_FIFO_OK) {
         s->nested_status = status;
      }
   }
   return s->list_action;
}

static
void
on_misc(void *user, uint8_t opcode)
{
   sink *s = user;
   s->misc_count++;
   s->last_misc = opcode;
}

static
void
on_unknown(void *user, uint8_t opcode)
{
   sink *s = user;
   s->unknown_count++;
   s->last_unknown = opcode;
}

static
void
make_decoder(sink *s, gx_fifo_decoder *decoder)
{
   gx_fifo_callbacks callbacks;

   memset(s, 0, sizeof(*s));
   memset(&callbacks, 0, sizeof(callbacks));
   callbacks.user = s;
   callbacks.on_cp = on_cp;
   callbacks.on_xf = on_xf;
   callbacks.on_indexed_xf = on_indexed_xf;
   callbacks.on_bp = on_bp;
   callbacks.on_primitive = on_primitive;
   callbacks.on_display_list = on_display_list;
   callbacks.on_misc = on_misc;
   callbacks.on_unknown = on_unknown;
   GX_CHECK(gx_fifo_decoder_init(decoder, &callbacks));
   s->decoder = decoder;
}

/* Load VCD_LO and VAT A so VAT 0 holds a direct float xyz position. */
static
void
load_position_format(gx_fifo_decoder *decoder, sink *s)
{
   const uint8_t vcd[] = {0x08, 0x50, 0x00, 0x00, 0x02, 0x00};
   const uint8_t vat[] = {0x08, 0x70, 0x00, 0x00, 0x00, 0x09};

   GX_CHECK(gx_fifo_decode(decoder, vcd, sizeof(vcd)) == GX_FIFO_OK);
   GX_CHECK(gx_fifo_decode(decoder, vat, sizeof(vat)) == GX_FIFO_OK);
   GX_CHECK(s->cp_count == 2);
   GX_CHECK(gx_cp_vertex_size(&decoder->cp, 0) == 12);
}

GX_TEST(fifo_decode_rejects_invalid_arguments)
{
   gx_fifo_decoder decoder;
   gx_fifo_callbacks callbacks;

   memset(&callbacks, 0, sizeof(callbacks));
   GX_CHECK(!gx_fifo_decoder_init(NULL, NULL));
   GX_CHECK(gx_fifo_decoder_init(&decoder, NULL));
   GX_CHECK(gx_fifo_decode(&decoder, NULL, 1) == GX_FIFO_INVALID_ARGUMENT);
   GX_CHECK(gx_fifo_decode(NULL, NULL, 0) == GX_FIFO_INVALID_ARGUMENT);
   GX_CHECK(gx_fifo_decode_list(NULL, NULL, 0) == GX_FIFO_INVALID_ARGUMENT);
   GX_CHECK(gx_fifo_decode(&decoder, NULL, 0) == GX_FIFO_OK);
   GX_CHECK(gx_fifo_decoder_init(&decoder, &callbacks));
   GX_CHECK(gx_fifo_decode(&decoder, (const uint8_t *)"", 0) == GX_FIFO_OK);
}

GX_TEST(fifo_decode_cp_register)
{
   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);
   const uint8_t stream[] = {0x08, 0x50, 0x00, 0x00, 0x02, 0x00,
                            0x00, 0x00, 0x00, 0x00};

   GX_CHECK(gx_fifo_decode(&decoder, stream, sizeof(stream)) == GX_FIFO_OK);
   GX_CHECK(s.cp_count == 1);
   GX_CHECK(s.last_cp_command == 0x50);
   GX_CHECK(s.last_cp_value == 0x200);
   GX_CHECK(decoder.cp.vcd_lo == 0x200);
   /* The two trailing NOP bytes are part of the padding and decode as NOP. */
   GX_CHECK(decoder.command_count == 2);
}

GX_TEST(fifo_decode_xf_register)
{
   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);
   /* Address 0x1004, count field 1 (two values). */
   const uint8_t stream[] = {0x10, 0x00, 0x01, 0x10, 0x04,
                             0x00, 0x00, 0x00, 0x01,
                             0x00, 0x00, 0x00, 0x02};

   GX_CHECK(gx_fifo_decode(&decoder, stream, sizeof(stream)) == GX_FIFO_OK);
   GX_CHECK(s.xf_count == 1);
   GX_CHECK(s.last_xf_address == 0x1004);
   GX_CHECK(s.last_xf_values == 2);
}

GX_TEST(fifo_decode_xf_maximum_count)
{
   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);
   uint8_t stream[5 + 16 * 4];

   /* Count field 0 means one value, not sixteen. */
   memset(stream, 0, sizeof(stream));
   stream[0] = 0x10;
   GX_CHECK(gx_fifo_decode(&decoder, stream, 8) == GX_FIFO_TRUNCATED);
   GX_CHECK(gx_fifo_decode(&decoder, stream, 9) == GX_FIFO_OK);
   GX_CHECK(s.last_xf_values == 1);
}

GX_TEST(fifo_decode_indexed_xf)
{
   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);
   const uint8_t xf_a[] = {0x20, 0x00, 0x13, 0x33, 0xC5};
   const uint8_t xf_b[] = {0x28, 0xFF, 0xFF, 0xFF, 0xFF};
   const uint8_t xf_c[] = {0x30, 0x00, 0x00, 0x00, 0x00};
   const uint8_t xf_d[] = {0x38, 0x00, 0x00, 0x00, 0x00};

   GX_CHECK(gx_fifo_decode(&decoder, xf_a, sizeof(xf_a)) == GX_FIFO_OK);
   GX_CHECK(s.indexed_count == 1);
   GX_CHECK(s.last_array == GX_INDEXED_XF_A);
   GX_CHECK(s.last_index == 0x13);
   GX_CHECK(s.last_indexed_address == 0x3C5);
   GX_CHECK(s.last_indexed_count == 4);

   GX_CHECK(gx_fifo_decode(&decoder, xf_b, sizeof(xf_b)) == GX_FIFO_OK);
   GX_CHECK(s.last_array == GX_INDEXED_XF_B);
   GX_CHECK(s.last_index == 0xFFFF);
   GX_CHECK(s.last_indexed_address == 0xFFF);
   GX_CHECK(s.last_indexed_count == 16);
   GX_CHECK(gx_fifo_decode(&decoder, xf_c, sizeof(xf_c)) == GX_FIFO_OK);
   GX_CHECK(s.last_array == GX_INDEXED_XF_C);
   GX_CHECK(gx_fifo_decode(&decoder, xf_d, sizeof(xf_d)) == GX_FIFO_OK);
   GX_CHECK(s.last_array == GX_INDEXED_XF_D);
   GX_CHECK(s.indexed_count == 4);
}

GX_TEST(fifo_decode_bp_register)
{
   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);
   const uint8_t stream[] = {0x61, 0x20, 0x12, 0x34, 0x56};

   GX_CHECK(gx_fifo_decode(&decoder, stream, sizeof(stream)) == GX_FIFO_OK);
   GX_CHECK(s.bp_count == 1);
   GX_CHECK(s.last_bp_command == 0x20);
   GX_CHECK(s.last_bp_value == 0x123456);
}

/* Both are a single byte: GX_InvVtxCache() writes 0x48 and nothing else. The
 * command right behind each one must survive. */
GX_TEST(fifo_decode_metrics_and_cache_invalidate)
{
   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);
   const uint8_t stream[] = {0x44,
                            0x61, 0x20, 0x12, 0x34, 0x56,
                            0x48,
                            0x61, 0x21, 0x65, 0x43, 0x21};

   GX_CHECK(gx_fifo_decode(&decoder, stream, sizeof(stream)) == GX_FIFO_OK);
   GX_CHECK(s.misc_count == 2);
   GX_CHECK(s.last_misc == 0x48);
   GX_CHECK(s.bp_count == 2);
   GX_CHECK(s.last_bp_command == 0x21);
   GX_CHECK(s.last_bp_value == 0x654321);
}

/* At the end of the captured data the byte is complete: the decoder must not
 * wait for more. */
GX_TEST(fifo_decode_cache_invalidate_at_the_end)
{
   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);
   const uint8_t stream[] = {0x48};

   GX_CHECK(gx_fifo_decode(&decoder, stream, sizeof(stream)) == GX_FIFO_OK);
   GX_CHECK(s.misc_count == 1);
}

GX_TEST(fifo_decode_nop_run)
{
   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);
   const uint8_t stream[] = {0x00, 0x00, 0x00, 0x00, 0x00};

   GX_CHECK(gx_fifo_decode(&decoder, stream, sizeof(stream)) == GX_FIFO_OK);
   GX_CHECK(decoder.command_count == 1);
}

GX_TEST(fifo_decode_unknown_opcode_resyncs)
{
   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);
   const uint8_t stream[] = {0x04, 0x61, 0x20, 0x00, 0x00, 0x00, 0x00};

   GX_CHECK(gx_fifo_decode(&decoder, stream, sizeof(stream)) == GX_FIFO_OK);
   GX_CHECK(s.unknown_count == 1);
   GX_CHECK(s.last_unknown == 0x04);
   GX_CHECK(s.bp_count == 1);
   GX_CHECK(decoder.command_count == 3);
}

GX_TEST(fifo_decode_primitive)
{
   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);
   load_position_format(&decoder, &s);

   /* Triangles, VAT 0, three vertices of 12 bytes. */
   uint8_t stream[3 + 3 * 12];

   memset(stream, 0, sizeof(stream));
   stream[0] = 0x90;
   stream[1] = 0x00;
   stream[2] = 0x03;

   GX_CHECK(gx_fifo_decode(&decoder, stream, sizeof(stream)) == GX_FIFO_OK);
   GX_CHECK(s.primitive_count == 1);
   GX_CHECK(s.last_primitive.primitive == GX_PRIMITIVE_TRIANGLES);
   GX_CHECK(s.last_primitive.vat == 0);
   GX_CHECK(s.last_primitive.count == 3);
   GX_CHECK(s.last_primitive.vertex_size == 12);
}

GX_TEST(fifo_decode_primitive_types)
{
   static const struct
   {
      uint8_t opcode;
      gx_primitive primitive;
      uint8_t vat;
   } cases[] = {
      {0x80, GX_PRIMITIVE_QUADS, 0},
      {0x88, GX_PRIMITIVE_QUADS_2, 0},
      {0x90, GX_PRIMITIVE_TRIANGLES, 0},
      {0x98, GX_PRIMITIVE_TRIANGLE_STRIP, 0},
      {0xA0, GX_PRIMITIVE_TRIANGLE_FAN, 0},
      {0xA8, GX_PRIMITIVE_LINES, 0},
      {0xB0, GX_PRIMITIVE_LINE_STRIP, 0},
      {0xB8, GX_PRIMITIVE_POINTS, 0},
      {0xBF, GX_PRIMITIVE_POINTS, 7},
   };

   for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      gx_fifo_decoder decoder;
      sink s;

      make_decoder(&s, &decoder);
      /* VAT 7 gets a direct float xyz position so 0xBF is decodable. */
   GX_CHECK(gx_cp_load(&decoder.cp, 0x97, 0x09));
   GX_CHECK(gx_cp_load(&decoder.cp, 0x50, 1u << 9));

      const uint8_t stream[] = {cases[i].opcode, 0x00, 0x01,
                                0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
      GX_CHECK(gx_fifo_decode(&decoder, stream, sizeof(stream)) == GX_FIFO_OK);
      GX_CHECK(s.primitive_count == 1);
      GX_CHECK(s.last_primitive.primitive == cases[i].primitive);
      GX_CHECK(s.last_primitive.vat == cases[i].vat);
   }
}

GX_TEST(fifo_decode_primitive_undefined_vat_fails)
{
   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);
   load_position_format(&decoder, &s);

   /* VAT 1 declares a color in the undefined format 6, so its vertex size
    * cannot be computed and the stream cannot be walked past this point. */
   GX_CHECK(gx_cp_load(&decoder.cp, 0x50, 1u << 13));
   GX_CHECK(gx_cp_load(&decoder.cp, 0x71, 6u << 14));
   const uint8_t stream[] = {0x99, 0x00, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
   const gx_fifo_status status = gx_fifo_decode(&decoder, stream, sizeof(stream));

   GX_CHECK(status == GX_FIFO_BAD_VERTEX_SIZE);
   GX_CHECK(s.primitive_count == 0);
}

GX_TEST(fifo_decode_primitive_count_16bit)
{
   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);
   load_position_format(&decoder, &s);

   /* 300 vertices: the count is a big-endian 16-bit field, not a nibble. */
   uint8_t stream[3 + 300 * 12];

   memset(stream, 0, sizeof(stream));
   stream[0] = 0x98;
   stream[1] = 0x01;
   stream[2] = 0x2C;
   GX_CHECK(gx_fifo_decode(&decoder, stream, sizeof(stream)) == GX_FIFO_OK);
   GX_CHECK(s.last_primitive.count == 300);
}

GX_TEST(fifo_decode_truncated_commands)
{
   static const uint8_t cp[] = {0x08, 0x50, 0x00};
   static const uint8_t bp[] = {0x61, 0x20, 0x00};
   static const uint8_t list[] = {0x40, 0x00, 0x00, 0x00, 0x10};
   static const uint8_t xf[] = {0x10, 0x00, 0x01, 0x00, 0x04, 0x00, 0x00};
   static const uint8_t primitive[] = {0x98, 0x00, 0x01};

   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);
   GX_CHECK(gx_fifo_decode(&decoder, cp, sizeof(cp)) == GX_FIFO_TRUNCATED);
   GX_CHECK(s.cp_count == 0);
   GX_CHECK(gx_cp_load(&decoder.cp, 0x50, 1u << 9));
   GX_CHECK(gx_cp_load(&decoder.cp, 0x70, 0x09));
   GX_CHECK(gx_fifo_decode(&decoder, bp, sizeof(bp)) == GX_FIFO_TRUNCATED);
   GX_CHECK(gx_fifo_decode(&decoder, list, sizeof(list)) == GX_FIFO_TRUNCATED);
   GX_CHECK(s.list_count == 0);
   GX_CHECK(gx_fifo_decode(&decoder, xf, sizeof(xf)) == GX_FIFO_TRUNCATED);
   GX_CHECK(s.xf_count == 0);
   GX_CHECK(gx_fifo_decode(&decoder, primitive, 2) == GX_FIFO_TRUNCATED);
   GX_CHECK(gx_fifo_decode(&decoder, primitive, 3) == GX_FIFO_TRUNCATED);
   GX_CHECK(s.primitive_count == 0);
}

GX_TEST(fifo_decode_display_list_nests)
{
   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);
   const uint8_t nested_bp[] = {0x61, 0x20, 0x00, 0x00, 0x01};
   const uint8_t outer_bp[] = {0x61, 0x21, 0x00, 0x00, 0x02};
   uint8_t stream[14];

   /* Outer: call list then BP. */
   memcpy(stream, (const uint8_t[]){0x40, 0x00, 0x00, 0x10, 0x20,
                                   0x00, 0x00, 0x00, 0x20}, 9);
   memcpy(&stream[9], outer_bp, 5);

   s.nested = nested_bp;
   s.nested_length = sizeof(nested_bp);
   GX_CHECK(gx_fifo_decode(&decoder, stream, sizeof(stream)) == GX_FIFO_OK);
   GX_CHECK(s.list_count == 1);
   GX_CHECK(s.last_list_address == 0x1020);
   GX_CHECK(s.last_list_size == 0x20);
   GX_CHECK(s.nested_status == GX_FIFO_OK);
   GX_CHECK(s.bp_count == 2);
   GX_CHECK(s.last_bp_command == 0x21);
   GX_CHECK(decoder.list_depth == 0);
}

GX_TEST(fifo_decode_display_list_depth_limit)
{
   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);

   /* A list that calls itself: the innermost entry is refused at the depth
    * limit and the depth is unwound on the way back out. */
   const uint8_t loop[] = {0x40, 0x00, 0x00, 0x00, 0x20,
                           0x00, 0x00, 0x00, 0x20};

   s.nested = loop;
   s.nested_length = sizeof(loop);
   GX_CHECK(gx_fifo_decode(&decoder, loop, sizeof(loop)) == GX_FIFO_OK);
   GX_CHECK(s.nested_status == GX_FIFO_LIST_DEPTH);
   /* One call from the stream plus one per accepted nesting level. */
   GX_CHECK(s.list_count == GX_FIFO_MAX_LIST_DEPTH + 1);
   GX_CHECK(decoder.list_depth == 0);
}

GX_TEST(fifo_decode_display_list_stop)
{
   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);
   const uint8_t stream[] = {0x40, 0x00, 0x00, 0x00, 0x01,
                             0x00, 0x00, 0x00, 0x09,
                             0x61, 0x21, 0x00, 0x00, 0x02};

   s.list_action = GX_LIST_STOP;
   GX_CHECK(gx_fifo_decode(&decoder, stream, sizeof(stream)) == GX_FIFO_STOPPED);
   GX_CHECK(s.list_count == 1);
   GX_CHECK(s.bp_count == 0);
}

GX_TEST(fifo_decode_command_budget)
{
   gx_fifo_decoder decoder;
   sink s;

   make_decoder(&s, &decoder);
   const uint8_t stream[] = {0x00, 0x00, 0x00, 0x61, 0x21, 0x00, 0x00, 0x00, 0x61,
                             0x22, 0x00, 0x00, 0x00};

   decoder.max_commands = 2;
   GX_CHECK(gx_fifo_decode(&decoder, stream, sizeof(stream)) == GX_FIFO_BUDGET);
   GX_CHECK(s.bp_count == 1);
   GX_CHECK(decoder.command_count == 2);
}
