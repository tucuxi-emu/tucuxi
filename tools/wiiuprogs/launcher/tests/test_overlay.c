/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <string.h>

#include "test_font.h"
#include "vm/overlay.h"

static char s_text[VM_OVERLAY_LINES][VM_OVERLAY_TEXT];

static void
check_text(const char *actual, const char *expected)
{
   if (strcmp(actual, expected) != 0) {
      wii_test_failure(__FILE__, __LINE__, actual);
   }
}

WII_TEST(overlay_shows_what_happened_between_two_samples)
{
   /* Half a second in which a Wii would have run a fourth, over a counter
    * that wraps. */
   const vm_overlay_sample before = { .time_us = 0xFFFFFF00u, .ticks = 0xFFFFFFFFu,
                                      .pictures = 10, .vertices = 1000, .dropped = 5,
                                      .decode_us = 100 };
   vm_overlay_sample now = before;
   now.time_us += 500000u;
   now.ticks += 7593750u;
   now.pictures += 7u;
   now.vertices += 70000u;
   now.decode_us += 450000u;
   now.phases[WII_PROFILE_NATIVE] = 200;
   now.phases[WII_PROFILE_HELPER] = 40;
   now.phases[WII_PROFILE_MEMORY] = 10;
   now.phases[WII_PROFILE_GX] = 50;
   now.phases[WII_PROFILE_WAIT] = 175;
   now.phases[WII_PROFILE_DRAW] = 25;
   now.draws = 412;
   now.peak_draws = 2100;
   now.draw_limit = 2048;

   wii_overlay_config config = { .item = { false } };
   WII_CHECK(!vm_overlay_wanted(&config));
   WII_CHECK_U32(vm_overlay_text(&config, &before, &now, s_text), 0);
   for (unsigned i = 0; i < WII_OVERLAY_ITEMS; i++) {
      config.item[i] = true;
   }
   WII_CHECK(vm_overlay_wanted(&config));
   WII_CHECK_U32(vm_overlay_text(&config, &before, &now, s_text), VM_OVERLAY_LINES);
   check_text(s_text[0], "14.0 fps");
   check_text(s_text[1], "Speed 25%");
   check_text(s_text[2], "Draws 412 of 2048, most 2100");
   check_text(s_text[3], "Vertices 10000 a picture, 140.0 thousand/s");
   check_text(s_text[4], "Code 40%, helpers 10%, graphics 10%, devices 0%");
   check_text(s_text[5], "Waiting 35%, drawing 5%; graphics core busy 90%");

   memset(&config, 0, sizeof(config));
   config.item[WII_OVERLAY_DRAWS] = true;
   now.dropped = 325;
   WII_CHECK_U32(vm_overlay_text(&config, &before, &now, s_text), 1);
   check_text(s_text[0], "Draws 412 of 2048, most 2100, 320 DROPPED");
}

WII_TEST(overlay_of_a_stopped_program_does_not_divide_by_zero)
{
   const vm_overlay_sample same = { .time_us = 5 };
   wii_overlay_config config = { .item = { true, true, true, true, true } };
   WII_CHECK_U32(vm_overlay_text(&config, &same, &same, s_text), VM_OVERLAY_LINES);
   check_text(s_text[0], "0.0 fps");
   check_text(s_text[3], "Vertices 0.0 thousand/s");
}

WII_TEST(overlay_stays_inside_the_picture_in_every_corner)
{
   static vm_canvas_vertex vertices[VM_OVERLAY_VERTICES];
   static vm_canvas canvas;
   vm_canvas_init(&canvas, vertices, VM_OVERLAY_VERTICES);
   for (unsigned i = 0; i < VM_OVERLAY_LINES; i++) {
      memset(s_text[i], 'M', 60);
      s_text[i][60] = '\0';
   }
   for (unsigned corner = 0; corner < WII_OVERLAY_CORNERS; corner++) {
      vm_canvas_begin(&canvas, &s_font, 854, 480, VM_OVERLAY_WIDTH, VM_OVERLAY_HEIGHT);
      vm_overlay_draw(&canvas, (wii_overlay_corner) corner, s_text, VM_OVERLAY_LINES);
      WII_CHECK(canvas.used > 0 && canvas.dropped == 0);
      float left = 854.0f;
      float top = 480.0f;
      float right = 0.0f;
      float bottom = 0.0f;
      for (uint32_t i = 0; i < canvas.used; i++) {
         left = vertices[i].x < left ? vertices[i].x : left;
         right = vertices[i].x > right ? vertices[i].x : right;
         top = vertices[i].y < top ? vertices[i].y : top;
         bottom = vertices[i].y > bottom ? vertices[i].y : bottom;
      }
      WII_CHECK(left > 0.0f && top > 0.0f && right < 854.0f && bottom < 480.0f);
      const bool at_right = 854.0f - right < left;
      const bool at_bottom = 480.0f - bottom < top;
      WII_CHECK(at_right == (corner == WII_OVERLAY_TOP_RIGHT || corner == WII_OVERLAY_BOTTOM_RIGHT));
      WII_CHECK(at_bottom ==
                (corner == WII_OVERLAY_BOTTOM_LEFT || corner == WII_OVERLAY_BOTTOM_RIGHT));
   }
}
