/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The file of a frame dump. tools/tests/test_frame_dump.py reads the same
 * bytes as dump_writes_the_documented_bytes. */
#include "test.h"

#include <string.h>

#include "gx/dump.h"

typedef struct sink
{
   uint8_t bytes[512];
   size_t size;
   bool full;
} sink;

static bool
sink_write(void *user, const void *bytes, size_t size)
{
   sink *s = user;
   if (s->full || size > sizeof(s->bytes) - s->size) {
      return false;
   }
   memcpy(s->bytes + s->size, bytes, size);
   s->size += size;
   return true;
}

/* "Packs" data to its first two bytes. */
static size_t
two_bytes(void *user, const void *bytes, size_t size, void *out, size_t room)
{
   (void) user;
   if (size < 2 || room < 2) {
      return 0;
   }
   memcpy(out, bytes, 2);
   return 2;
}

GX_TEST(dump_writes_the_documented_bytes)
{
   sink s = { 0 };
   uint8_t scratch[16];
   gx_dump dump = { .write = sink_write, .user = &s };
   gx_dump_start(&dump);
   const gx_dump_numbers numbers = { { 1, 2, 3, 4, 1, 1 } };
   GX_CHECK(gx_dump_chunk(&dump, "PICT", &numbers, "\x0A\x0B\x0C\x0D", 4));
   dump.pack = two_bytes;
   dump.scratch = scratch;
   dump.scratch_size = sizeof(scratch);
   GX_CHECK(gx_dump_chunk(&dump, "GXCM", NULL, "abc", 3));
   GX_CHECK(gx_dump_chunk(&dump, "GXCM", NULL, "a", 1)); /* packing it fails */
   static const char expect[] =
      "TUCUXIFD\0\0\0\1\0\0\0\0"
      "PICT\0\0\0\1\0\0\0\2\0\0\0\3\0\0\0\4\0\0\0\1\0\0\0\1"
      "\0\0\0\0\0\0\0\4\0\0\0\4\x0A\x0B\x0C\x0D"
      "GXCM\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0"
      "\0\0\0\1\0\0\0\3\0\0\0\2" "ab"
      "GXCM\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0"
      "\0\0\0\0\0\0\0\1\0\0\0\1" "a";
   GX_CHECK(s.size == sizeof(expect) - 1);
   GX_CHECK(memcmp(s.bytes, expect, sizeof(expect) - 1) == 0);
   GX_CHECK(dump.written == s.size);
}

GX_TEST(dump_leaves_out_what_is_over_the_limit_but_not_text)
{
   sink s = { 0 };
   gx_dump dump = { .write = sink_write, .user = &s, .limit = GX_DUMP_HEADER_SIZE + 4 };
   GX_CHECK(!gx_dump_chunk(&dump, "PICT", NULL, "12345", 5));
   GX_CHECK(dump.omitted == 1 && s.size == 0);
   GX_CHECK(gx_dump_chunk(&dump, "PICT", NULL, "1234", 4));
   gx_dump_text(&dump, "line\n");
   GX_CHECK(s.size == 2 * GX_DUMP_HEADER_SIZE + 9);
   s.full = true;
   gx_dump_text(&dump, "line\n");
   GX_CHECK(dump.failed);
   s.full = false;
   GX_CHECK(!gx_dump_chunk(&dump, "GXCM", NULL, "1", 1));
}

GX_TEST(dump_finds_the_rectangle_that_changed)
{
   uint32_t before[5 * 4] = { 0 }; /* 4 wide, with a gap */
   uint32_t after[5 * 4] = { 0 };
   gx_dump_rect rect = { 9, 9, 9, 9 };
   after[4] = 1; /* in the gap */
   GX_CHECK(gx_dump_changed(before, after, 4, 4, 5, &rect) == 0);
   GX_CHECK(rect.x == 0 && rect.y == 0 && rect.width == 0 && rect.height == 0);
   after[5 * 1 + 2] = 7;
   after[5 * 3 + 1] = 8;
   GX_CHECK(gx_dump_changed(before, after, 4, 4, 5, &rect) == 2);
   GX_CHECK(rect.x == 1 && rect.y == 1 && rect.width == 2 && rect.height == 3);
   uint32_t cut[6];
   gx_dump_cut(after, 5, &rect, cut);
   GX_CHECK(cut[1] == 7 && cut[4] == 8 && cut[0] == 0 && cut[5] == 0);
}

GX_TEST(dump_describes_a_state)
{
   gx_draw_state state;
   memset(&state, 0, sizeof(state));
   state.gen.tev_stages = 2;
   state.gen.cull_mode = 1;
   state.blend.blend = true;
   state.blend.source = 4;
   state.blend.destination = 5;
   state.blend.color_update = true;
   state.depth.test = true;
   state.depth.func = 3;
   state.fog.c = 2u << 21;
   char text[512];
   const int length = gx_dump_describe_state(&state, text, sizeof(text));
   GX_CHECK(length > 0 && (size_t) length < sizeof(text));
   GX_CHECK(strstr(text, "stages=2 ") == text);
   GX_CHECK(strstr(text, " cull=back blend=add:4:5 write=rgb depth=lequal depth_write=0 ") != NULL);
   GX_CHECK(strstr(text, " fog=2 ") != NULL);
   GX_CHECK(strcmp(gx_dump_primitive_name(3), "triangle_strip") == 0);
   GX_CHECK(strcmp(gx_dump_primitive_name(8), "unknown") == 0);
}
