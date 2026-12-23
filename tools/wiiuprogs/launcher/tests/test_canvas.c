/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <math.h>
#include <string.h>

#include "test_font.h"
#include "vm/canvas.h"

static vm_canvas_vertex s_vertices[4096];
static const vm_text_style s_ten = { 10.0f, false }; /* 5 units a character */

static vm_canvas
new_canvas(uint32_t capacity)
{
   vm_canvas canvas;
   vm_canvas_init(&canvas, s_vertices, capacity);
   vm_canvas_begin(&canvas, &s_font, 200, 100, 100.0f, 50.0f);
   return canvas;
}

WII_TEST(utf8_reads_characters_and_skips_damage)
{
   /* a, e acute, hiragana a, dolphin */
   static const char text[] = "a\xC3\xA9\xE3\x81\x82\xF0\x9F\x90\xAC";
   size_t at = 0;
   WII_CHECK_U32(vm_utf8_next(text, SIZE_MAX, &at), 'a');
   WII_CHECK_U32(vm_utf8_next(text, SIZE_MAX, &at), 0xE9);
   WII_CHECK_U32(vm_utf8_next(text, SIZE_MAX, &at), 0x3042);
   WII_CHECK_U32(vm_utf8_next(text, SIZE_MAX, &at), 0x1F42C);
   WII_CHECK_U32(vm_utf8_next(text, SIZE_MAX, &at), 0);
   WII_CHECK_U32(vm_utf8_next(text, SIZE_MAX, &at), 0); /* stays at the end */

   /* A lone continuation, an overlong '/', a surrogate, and a character cut
    * by the end of the text, as meta.xml fields are. */
   static const char bad[] = "\x80\xC0\xAF\xED\xA0\x80z\xE3\x81";
   at = 0;
   WII_CHECK_U32(vm_utf8_next(bad, SIZE_MAX, &at), 'z');
   WII_CHECK_U32(vm_utf8_next(bad, SIZE_MAX, &at), 0);
   /* The length ends the text too, even inside a character. */
   at = 0;
   WII_CHECK_U32(vm_utf8_next(text, 2, &at), 'a');
   WII_CHECK_U32(vm_utf8_next(text, 2, &at), 0);
}

static bool
line_is(const char *text, const vm_text_line *line, const char *expected)
{
   return line->length == strlen(expected) &&
          memcmp(text + line->start, expected, line->length) == 0;
}

WII_TEST(text_wraps_at_spaces_and_line_breaks)
{
   static const char text[] = "one two three\r\n\n  end";
   vm_text_line lines[8];
   const uint32_t count = vm_text_wrap(&s_font, s_ten, text, 40.0f, lines, 8);
   WII_CHECK_U32(count, 4);
   WII_CHECK(line_is(text, &lines[0], "one two"));
   WII_CHECK(line_is(text, &lines[1], "three"));
   WII_CHECK_U32(lines[2].length, 0);
   WII_CHECK(line_is(text, &lines[3], "  end"));
}

WII_TEST(text_wrap_breaks_long_words_and_always_ends)
{
   static const char word[] = "abcdefghij kl";
   vm_text_line lines[16];
   WII_CHECK_U32(vm_text_wrap(&s_font, s_ten, word, 20.0f, lines, 16), 4);
   WII_CHECK(line_is(word, &lines[0], "abcd"));
   WII_CHECK(line_is(word, &lines[2], "ij"));
   WII_CHECK(line_is(word, &lines[3], "kl"));
   /* Narrower than any character: one on each line. */
   WII_CHECK_U32(vm_text_wrap(&s_font, s_ten, "abc", 1.0f, lines, 16), 3);
   /* Japanese has no spaces. */
   WII_CHECK_U32(vm_text_wrap(&s_font, s_ten, "\xE3\x81\x82\xE3\x81\x82\xE3\x81\x82", 10.0f,
                              lines, 16), 2);
   WII_CHECK_U32(vm_text_wrap(&s_font, s_ten, "", 10.0f, lines, 16), 0);
   WII_CHECK_U32(vm_text_wrap(&s_font, s_ten, "a\nb\nc", 10.0f, lines, 2), 2);
}

WII_TEST(canvas_scales_units_to_pixels)
{
   vm_canvas canvas = new_canvas(64);
   const vm_area area = { 10.0f, 5.0f, 20.0f, 10.0f };
   const vm_color red = vm_color_hex(0xFF0000u, 1.0f);
   vm_canvas_rect(&canvas, &area, red, red, red, red);
   WII_CHECK_U32(canvas.used, 6);
   WII_CHECK(canvas.vertices[0].x == 20.0f && canvas.vertices[0].y == 10.0f);
   WII_CHECK(canvas.vertices[2].x == 60.0f && canvas.vertices[2].y == 30.0f);
   WII_CHECK(canvas.vertices[0].color.r == 1.0f && canvas.vertices[0].color.g == 0.0f);
}

WII_TEST(canvas_joins_draws_that_share_texture_and_clip)
{
   vm_canvas canvas = new_canvas(4096);
   const vm_area area = { 10.0f, 10.0f, 20.0f, 10.0f };
   const vm_color white = vm_color_hex(0xFFFFFFu, 1.0f);
   const float uv[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
   vm_canvas_rect(&canvas, &area, white, white, white, white);
   vm_canvas_text(&canvas, 0.0f, 20.0f, s_ten, VM_TEXT_LEFT, white, "ab", SIZE_MAX);
   WII_CHECK_U32(canvas.batch_count, 1);
   vm_canvas_image(&canvas, &area, uv, white);
   WII_CHECK_U32(canvas.batch_count, 2);
   vm_canvas_clip(&canvas, &area);
   vm_canvas_image(&canvas, &area, uv, white);
   WII_CHECK_U32(canvas.batch_count, 3);
   WII_CHECK_U32(canvas.batches[2].clip_x, 20);
   WII_CHECK_U32(canvas.batches[2].clip_height, 20);
   uint32_t total = 0;
   for (uint32_t i = 0; i < canvas.batch_count; i++) {
      WII_CHECK_U32(canvas.batches[i].first, total);
      total += canvas.batches[i].count;
   }
   WII_CHECK_U32(total, canvas.used);
}

WII_TEST(canvas_clip_stays_on_the_target)
{
   vm_canvas canvas = new_canvas(64);
   const vm_area beyond = { -50.0f, -50.0f, 1000.0f, 1000.0f };
   vm_canvas_clip(&canvas, &beyond);
   WII_CHECK_U32(canvas.clip[2], 200);
   WII_CHECK_U32(canvas.clip[3], 100);
   /* Nothing is drawn through a clip that is off the target. */
   const vm_area off = { 500.0f, 0.0f, 10.0f, 10.0f };
   vm_canvas_clip(&canvas, &off);
   const vm_color white = vm_color_hex(0xFFFFFFu, 1.0f);
   vm_canvas_rect(&canvas, &beyond, white, white, white, white);
   WII_CHECK_U32(canvas.used, 0);
}

WII_TEST(canvas_leaves_out_what_does_not_fit)
{
   vm_canvas canvas = new_canvas(10);
   const vm_area area = { 0.0f, 0.0f, 10.0f, 10.0f };
   const vm_color white = vm_color_hex(0xFFFFFFu, 1.0f);
   vm_canvas_rect(&canvas, &area, white, white, white, white);
   vm_canvas_rect(&canvas, &area, white, white, white, white);
   vm_canvas_round_rect(&canvas, &area, 3.0f, 0.0f, white, white);
   WII_CHECK_U32(canvas.used, 6);
   WII_CHECK(canvas.dropped > 6u);
   WII_CHECK_U32(canvas.batches[0].count, 6);
}

WII_TEST(canvas_shapes_stay_within_a_pixel_of_their_bounds)
{
   vm_canvas canvas = new_canvas(4096);
   const vm_area area = { 20.0f, 10.0f, 40.0f, 20.0f }; /* pixels 40..120, 20..60 */
   const vm_color white = vm_color_hex(0xFFFFFFu, 1.0f);
   const float radii[] = { 0.0f, 4.0f, 10.0f, 500.0f };
   for (unsigned i = 0; i < 4; i++) {
      vm_canvas_round_rect(&canvas, &area, radii[i], 0.0f, white, white);
      vm_canvas_round_frame(&canvas, &area, radii[i], 2.0f, white);
   }
   vm_canvas_disc(&canvas, 40.0f, 20.0f, 10.0f, white, white);
   vm_canvas_ring(&canvas, 40.0f, 20.0f, 10.0f, 2.0f, white);
   WII_CHECK_U32(canvas.dropped, 0);
   for (uint32_t i = 0; i < canvas.used; i++) {
      const vm_canvas_vertex *v = &canvas.vertices[i];
      WII_CHECK(isfinite(v->x) && isfinite(v->y));
      WII_CHECK(v->x >= 39.4f && v->x <= 120.6f && v->y >= 19.4f && v->y <= 60.6f);
   }
}

WII_TEST(canvas_text_is_cut_to_its_width)
{
   vm_canvas canvas = new_canvas(4096);
   const vm_color white = vm_color_hex(0xFFFFFFu, 1.0f);
   /* 5 units each: ten characters fit in 50, eleven do not. */
   WII_CHECK(vm_canvas_text_fit(&canvas, 0.0f, 20.0f, s_ten, VM_TEXT_LEFT, white, "abcdefghij",
                                50.0f) == 50.0f);
   WII_CHECK_U32(canvas.used, 60);
   vm_canvas_begin(&canvas, &s_font, 200, 100, 100.0f, 50.0f);
   const float width = vm_canvas_text_fit(&canvas, 90.0f, 20.0f, s_ten, VM_TEXT_RIGHT, white,
                                          "abcdefghijk", 50.0f);
   WII_CHECK(width == 50.0f); /* seven and three dots */
   WII_CHECK_U32(canvas.used, 60);
   WII_CHECK(canvas.vertices[0].x == 80.0f);
}
