/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Where the guest's picture goes on the TV and the GamePad. */
#include "test.h"

#include <math.h>
#include <stddef.h>

#include "gx/screen.h"

static bool
is(const gx_screen_rect *rect, float x, float y, float width, float height)
{
   return fabsf(rect->x - x) < 0.01f && fabsf(rect->y - y) < 0.01f &&
          fabsf(rect->width - width) < 0.01f && fabsf(rect->height - height) < 0.01f;
}

GX_TEST(screen_shows_480_lines_as_4_3_on_a_wide_tv)
{
   const gx_screen_rect shown = { 0, 0, 640, 480 };
   gx_screen_view view;
   GX_CHECK(gx_screen_place(1280, 720, 16.0f / 9.0f, &shown, &view));
   GX_CHECK(is(&view.picture, 160, 0, 960, 720));
   /* 1.5 times both ways; the EFB's last 48 lines fall below the screen. */
   GX_CHECK(is(&view.viewport, 160, 0, 960, 792));
   /* Text drawn point by point has gaps unless the points grow too. */
   GX_CHECK(view.pixel_width == 1.5f && view.pixel_height == 1.5f);
}

GX_TEST(screen_fills_a_4_3_tv_with_a_wide_target)
{
   gx_screen_view view;
   GX_CHECK(gx_screen_place(1280, 720, 4.0f / 3.0f, NULL, &view));
   GX_CHECK(is(&view.picture, 0, 0, 1280, 720));
   GX_CHECK(is(&view.viewport, 0, 0, 1280, 792));
}

GX_TEST(screen_is_pixel_exact_on_the_gamepad)
{
   gx_screen_view view;
   GX_CHECK(gx_screen_place(854, 480, 854.0f / 480.0f, NULL, &view));
   GX_CHECK(is(&view.picture, 107, 0, 640, 480));
   GX_CHECK(is(&view.viewport, 107, 0, 640, 528));
   GX_CHECK(view.pixel_width == 1.0f && view.pixel_height == 1.0f);
}

GX_TEST(screen_scales_a_part_of_the_efb_to_the_whole_picture)
{
   /* A 320x240 mode copied from the middle of the EFB. */
   const gx_screen_rect shown = { 160, 100, 320, 240 };
   gx_screen_view view;
   GX_CHECK(gx_screen_place(1280, 720, 16.0f / 9.0f, &shown, &view));
   GX_CHECK(is(&view.picture, 160, 0, 960, 720));
   GX_CHECK(is(&view.viewport, 160 - 480, -300, 1920, 1584));
}

GX_TEST(screen_letterboxes_a_narrow_screen_and_rejects_none)
{
   gx_screen_view view;
   GX_CHECK(gx_screen_place(600, 600, 1.0f, NULL, &view));
   GX_CHECK(is(&view.picture, 0, 75, 600, 450));
   GX_CHECK(!gx_screen_place(0, 720, 1.0f, NULL, &view));
   GX_CHECK(!gx_screen_place(1280, 720, 0.0f, NULL, &view));
}

GX_TEST(screen_scales_the_scissor_and_cuts_it_to_the_picture)
{
   const gx_screen_rect shown = { 0, 0, 640, 480 };
   gx_screen_view view;
   gx_screen_rect box;
   GX_CHECK(gx_screen_place(1280, 720, 16.0f / 9.0f, &shown, &view));
   /* The whole EFB is the whole picture: its lowest 48 lines do not show. */
   GX_CHECK(gx_screen_scissor(&view, &(gx_scissor){ 0, 0, 640, 528 }, &box));
   GX_CHECK(is(&box, 160, 0, 960, 720));
   GX_CHECK(gx_screen_scissor(&view, &(gx_scissor){ 100, 40, 200, 100 }, &box));
   GX_CHECK(is(&box, 310, 60, 300, 150));
   /* Boxes that touch stay together, though 1.5 pixels are not whole. */
   gx_screen_rect left, right;
   GX_CHECK(gx_screen_scissor(&view, &(gx_scissor){ 0, 0, 5, 10 }, &left));
   GX_CHECK(gx_screen_scissor(&view, &(gx_scissor){ 5, 0, 5, 10 }, &right));
   GX_CHECK(left.x + left.width == right.x);
   GX_CHECK(!gx_screen_scissor(&view, &(gx_scissor){ 0, 490, 640, 20 }, &box));
   GX_CHECK(!gx_screen_scissor(&view, &(gx_scissor){ 10, 10, 0, 10 }, &box));
}
