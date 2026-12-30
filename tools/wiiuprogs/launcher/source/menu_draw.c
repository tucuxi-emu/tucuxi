/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file menu_draw.c
 * @brief What the menu looks like: river water with rising bubbles, a list
 *        of rows, the details of one program.
 *
 * The colours are those of the project's icon. Everything is drawn from
 * shapes and the font; the only pictures are those of the apps and channels, and
 * the logo.
 */
#include "menu.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "menu_layout.h"
#include "vm/build.h"

#define PI 3.14159265f

/* The icon's colours. */
#define WATER_LIGHT 0x1F8AA0u
#define WATER_MIDDLE 0x0E5268u
#define WATER_DEEP 0x062B3Bu
#define FOAM 0xE4F5F7u
#define DOLPHIN 0xF2B9B2u
#define INK 0x07303Fu
#define PANEL_TOP 0x0F4A5Eu
#define PANEL_BOTTOM 0x083546u
#define SOFT_TEXT 0xB9DDE4u /* less important text on dark water */
#define INK_SOFT 0x2F6273u  /* and on foam */

/* Vertical pieces of the waves across the picture. */
#define WAVE_PIECES 48u
#define BUBBLES 22u

static const vm_text_style s_title = { 38.0f, true };
static const vm_text_style s_heading = { 40.0f, true };
static const vm_text_style s_name = { 30.0f, true };
static const vm_text_style s_body = { 24.0f, false };
static const vm_text_style s_small = { 22.0f, false };
static const vm_text_style s_tab = { 24.0f, true };
static const vm_text_style s_button = { 28.0f, true };

/* The baseline that centres capitals of a size on y. */
static float
centred(float y, vm_text_style style)
{
   return y + style.size * 0.36f;
}

/* A fixed value from 0 to 1 for each bubble and property. */
static float
scatter(uint32_t index, uint32_t property)
{
   uint32_t value = (index * 8u + property + 1u) * 2654435761u;
   value ^= value >> 15;
   value *= 2246822519u;
   value ^= value >> 13;
   return (float) (value & 0xFFFFu) / 65536.0f;
}

/* sin(2 pi t / period), exact however long the menu has been open. */
static float
swing(double time, float period, float phase)
{
   return sinf(((float) fmod(time / (double) period, 1.0) + phase) * 2.0f * PI);
}

static void
draw_bubble(vm_canvas *canvas, float x, float y, float radius, float alpha)
{
   vm_canvas_disc(canvas, x, y, radius, vm_color_hex(FOAM, 0.02f * alpha),
                  vm_color_hex(FOAM, 0.16f * alpha));
   vm_canvas_ring(canvas, x, y, radius, 2.0f, vm_color_hex(FOAM, 0.62f * alpha));
   vm_canvas_disc(canvas, x - radius * 0.38f, y - radius * 0.40f, radius * 0.17f,
                  vm_color_hex(0xFFFFFFu, 0.75f * alpha), vm_color_hex(0xFFFFFFu, 0.6f * alpha));
}

static void
draw_water(vm_canvas *canvas, double time)
{
   const vm_color light = vm_color_hex(WATER_LIGHT, 1.0f);
   const vm_color middle = vm_color_hex(WATER_MIDDLE, 1.0f);
   const vm_color deep = vm_color_hex(WATER_DEEP, 1.0f);
   const vm_area upper = { 0.0f, 0.0f, MENU_WIDTH, 330.0f };
   const vm_area lower = { 0.0f, 330.0f, MENU_WIDTH, MENU_HEIGHT - 330.0f };
   vm_canvas_rect(canvas, &upper, light, light, middle, middle);
   vm_canvas_rect(canvas, &lower, middle, middle, deep, deep);

   /* Sunlight from the surface, swaying slowly. */
   for (uint32_t i = 0; i < 5u; i++) {
      const float sway = swing(time, 17.0f + 4.0f * (float) i, 0.23f * (float) i);
      const float x = 60.0f + 270.0f * (float) i + 26.0f * sway;
      const float width = 70.0f + 34.0f * scatter(i, 6u);
      const float lean = -150.0f - 30.0f * sway;
      const float bottom = 560.0f + 120.0f * scatter(i, 7u);
      const float half = width * 0.5f;
      const vm_color bright = vm_color_hex(FOAM, 0.13f + 0.03f * sway);
      const vm_color edge = vm_color_hex(FOAM, 0.0f);
      const vm_color bright_side[4] = { edge, bright, edge, edge };
      const vm_color other_side[4] = { bright, edge, edge, edge };
      const float left_half[8] = { x, 90.0f, x + half, 90.0f, x + half + lean, bottom,
                                   x + lean - half, bottom };
      const float right_half[8] = { x + half, 90.0f, x + width, 90.0f,
                                    x + width + lean + half, bottom, x + half + lean, bottom };
      vm_canvas_quad(canvas, left_half, bright_side);
      vm_canvas_quad(canvas, right_half, other_side);
   }

   for (uint32_t i = 0; i < BUBBLES; i++) {
      const float size = scatter(i, 0u);
      const float radius = 4.0f + 20.0f * size * size;
      const double seconds = 16.0 + 14.0 * (double) (1.0f - size) + 6.0 * (double) scatter(i, 1u);
      const float risen = (float) fmod(time / seconds + (double) scatter(i, 2u), 1.0);
      const float y = MENU_HEIGHT + 40.0f - risen * (MENU_HEIGHT - 30.0f);
      if (y < 98.0f - radius) {
         continue; /* above the surface, behind the title */
      }
      const float x = scatter(i, 3u) * MENU_WIDTH +
                      (6.0f + 10.0f * size) *
                         swing(time, 5.0f + 4.0f * scatter(i, 4u), scatter(i, 5u));
      draw_bubble(canvas, x, y, radius, 0.85f);
   }
}

/* Height of the surface at x. */
static float
surface(float x, double time, float phase)
{
   const float slow = swing(time, 9.0f, x / 640.0f + phase);
   const float quick = swing(time, 6.0f, phase - x / 390.0f);
   return 98.0f + 5.0f * slow + 2.5f * quick;
}

/* A strip across the picture between two edges. */
static void
draw_strip(vm_canvas *canvas, const float *top, const float *bottom, vm_color top_color,
           vm_color bottom_color)
{
   const vm_color colors[4] = { top_color, top_color, bottom_color, bottom_color };
   const float width = MENU_WIDTH / (float) WAVE_PIECES;
   for (uint32_t i = 0; i < WAVE_PIECES; i++) {
      const float x = width * (float) i;
      const float points[8] = { x, top[i], x + width, top[i + 1u], x + width, bottom[i + 1u],
                                x, bottom[i] };
      vm_canvas_quad(canvas, points, colors);
   }
}

/* The tabs with how much is in each; the mark slides to the one shown. */
static void
draw_tabs(vm_canvas *canvas, const menu *menu)
{
   static const char *const names[MENU_TABS] = { "NAND", "SD", "Discs" };
   const float radius = menu_tab_bar.height * 0.5f;
   for (unsigned i = 0; i < MENU_TABS; i++) {
      const vm_area shape = { menu_tab_bar.x + (float) i * MENU_TAB_STEP, menu_tab_bar.y,
                              MENU_TAB_WIDTH, menu_tab_bar.height };
      vm_canvas_round_rect(canvas, &shape, radius, 0.0f, vm_color_hex(0x0A4155u, 0.62f),
                           vm_color_hex(0x062F40u, 0.62f));
      vm_canvas_round_frame(canvas, &shape, radius, 1.5f, vm_color_hex(0x7CC4D2u, 0.35f));
   }
   const vm_area mark = { menu_tab_bar.x + menu->tab_highlight, menu_tab_bar.y, MENU_TAB_WIDTH,
                          menu_tab_bar.height };
   vm_canvas_round_rect(canvas, &mark, radius, 0.0f, vm_color_hex(0xF6FCFDu, 1.0f),
                        vm_color_hex(0xCDEAEFu, 1.0f));
   vm_canvas_round_frame(canvas, &mark, radius, 3.0f, vm_color_hex(DOLPHIN, 1.0f));
   for (unsigned i = 0; i < MENU_TABS; i++) {
      char count[16];
      snprintf(count, sizeof(count), "%u", (unsigned) menu->tabs[i].count);
      /* Dark text as soon as most of the mark is under it. */
      const bool under =
         fabsf((float) i * MENU_TAB_STEP - menu->tab_highlight) < MENU_TAB_STEP * 0.5f;
      const float name = vm_text_width(canvas->font, s_tab, names[i], SIZE_MAX);
      const float number = vm_text_width(canvas->font, s_small, count, SIZE_MAX);
      const float x = menu_tab_bar.x + (float) i * MENU_TAB_STEP +
                      (MENU_TAB_WIDTH - name - 10.0f - number) * 0.5f;
      const float y = centred(menu_tab_bar.y + radius, s_tab);
      vm_canvas_text(canvas, x, y, s_tab, VM_TEXT_LEFT,
                     under ? vm_color_hex(INK, 1.0f) : vm_color_hex(0xFFFFFFu, 1.0f), names[i],
                     SIZE_MAX);
      vm_canvas_text(canvas, x + name + 10.0f, y, s_small, VM_TEXT_LEFT,
                     under ? vm_color_hex(INK_SOFT, 1.0f) : vm_color_hex(SOFT_TEXT, 1.0f),
                     count, SIZE_MAX);
   }
}

static void
draw_header(vm_canvas *canvas, const menu *menu, const menu_images *images)
{
   float zero[WAVE_PIECES + 1u];
   float edges[4][WAVE_PIECES + 1u];
   for (uint32_t i = 0; i <= WAVE_PIECES; i++) {
      const float x = MENU_WIDTH / (float) WAVE_PIECES * (float) i;
      const float back = surface(x, menu->time, 0.37f) + 8.0f;
      const float front = surface(x, menu->time, 0.0f);
      zero[i] = 0.0f;
      edges[0][i] = back;
      edges[1][i] = back + 1.5f; /* smooths the edge */
      edges[2][i] = front;
      edges[3][i] = front + 4.5f;
   }
   const vm_color far_water = vm_color_hex(0x8FD0DAu, 0.40f);
   draw_strip(canvas, zero, edges[0], far_water, far_water);
   draw_strip(canvas, edges[0], edges[1], far_water, vm_color_hex(0x8FD0DAu, 0.0f));
   draw_strip(canvas, zero, edges[2], vm_color_hex(0x0C4B60u, 1.0f),
              vm_color_hex(0x17748Au, 1.0f));
   /* The foam line, both edges smoothed. */
   for (uint32_t i = 0; i <= WAVE_PIECES; i++) {
      zero[i] = edges[2][i] - 1.5f;
   }
   draw_strip(canvas, zero, edges[2], vm_color_hex(FOAM, 0.0f), vm_color_hex(FOAM, 1.0f));
   draw_strip(canvas, edges[2], edges[3], vm_color_hex(FOAM, 1.0f), vm_color_hex(FOAM, 0.9f));
   for (uint32_t i = 0; i <= WAVE_PIECES; i++) {
      edges[2][i] = edges[3][i] + 1.5f;
   }
   draw_strip(canvas, edges[3], edges[2], vm_color_hex(FOAM, 0.9f), vm_color_hex(FOAM, 0.0f));

   const float middle = 52.0f;
   float x = MENU_ROW_LEFT;
   if (images->has_logo) {
      const vm_area logo = { x, middle - 30.0f, 60.0f, 60.0f };
      vm_canvas_image(canvas, &logo, images->logo_uv, vm_color_hex(0xFFFFFFu, 1.0f));
      x += 78.0f;
   }
   vm_canvas_text(canvas, x, centred(middle, s_title), s_title, VM_TEXT_LEFT,
                  vm_color_hex(0xFFFFFFu, 1.0f), VM_BUILD_TITLE, SIZE_MAX);
   x += vm_text_width(canvas->font, s_title, VM_BUILD_TITLE, SIZE_MAX) + 16.0f;
   if (menu->version) {
      /* On the title's baseline, as far as the tabs. */
      const float room = menu_tab_bar.x - 24.0f - x;
      vm_canvas_text_fit(canvas, x, centred(middle, s_title), s_small, VM_TEXT_LEFT,
                         vm_color_hex(SOFT_TEXT, 1.0f), menu->version, room);
   }
   draw_tabs(canvas, menu);
}

/* Between the list and the hints, what went wrong: the last start, or the scan.
 * Else what is being done. */
static void
draw_message(vm_canvas *canvas, const menu *menu)
{
   const char *text = menu->message[0] != '\0' ? menu->message : menu->status;
   const bool wrong = text[0] != '\0' && !(menu->message[0] != '\0' && menu->message_good);
   if (text[0] == '\0') {
      text = menu->notice;
   }
   if (text[0] == '\0') {
      return;
   }
   const float most = 1040.0f;
   const float wanted = vm_text_width(canvas->font, s_small, text, SIZE_MAX);
   const float width = (wanted < most ? wanted : most) + 48.0f;
   const float cx = MENU_WIDTH * 0.5f;
   const float middle = 630.0f;
   const vm_area pill = { cx - width * 0.5f, middle - 18.0f, width, 36.0f };
   vm_canvas_round_rect(canvas, &pill, 18.0f, 0.0f, vm_color_hex(wrong ? 0xF7CDC7u : 0xD5EEF5u, 1.0f),
                        vm_color_hex(wrong ? 0xE9A9A1u : 0xA9D6E3u, 1.0f));
   vm_canvas_text_fit(canvas, cx, centred(middle, s_small), s_small, VM_TEXT_CENTER,
                      vm_color_hex(wrong ? 0x40191Bu : 0x0A3444u, 1.0f), text, most);
}

/* The icon, or a tile that stands in for it. */
static void
draw_icon(vm_canvas *canvas, const menu_item *item, float x, float y, float scale)
{
   const float width = (float) MENU_ICON_WIDTH * scale;
   const float height = (float) MENU_ICON_HEIGHT * scale;
   const float border = 4.0f;
   const vm_area tile = { x - border, y - border, width + 2.0f * border,
                          height + 2.0f * border };
   if (item->has_icon) {
      const vm_area area = { x, y, width, height };
      vm_canvas_round_rect(canvas, &tile, 9.0f, 0.0f, vm_color_hex(INK, 0.85f),
                           vm_color_hex(INK, 0.85f));
      vm_canvas_image(canvas, &area, item->icon_uv, vm_color_hex(0xFFFFFFu, 1.0f));
      return;
   }
   const float cx = x + width * 0.5f;
   const float cy = y + height * 0.5f;
   const vm_color text = vm_color_hex(0xFFFFFFu, 0.96f);
   if (!item->app) {
      const vm_text_style style = { height * 0.44f, true };
      vm_canvas_round_rect(canvas, &tile, 9.0f, 0.0f, vm_color_hex(0x35606Fu, 1.0f),
                           vm_color_hex(0x204856u, 1.0f));
      vm_canvas_text(canvas, cx, centred(cy, style), style, VM_TEXT_CENTER, text, ".dol",
                     SIZE_MAX);
      return;
   }
   const vm_text_style style = { height * 0.62f, true };
   vm_canvas_round_rect(canvas, &tile, 9.0f, 0.0f, vm_color_hex(0x2FA3B7u, 1.0f),
                        vm_color_hex(0x146A80u, 1.0f));
   draw_bubble(canvas, x + width * 0.17f, y + height * 0.62f, height * 0.20f, 1.0f);
   draw_bubble(canvas, x + width * 0.30f, y + height * 0.24f, height * 0.11f, 1.0f);
   draw_bubble(canvas, x + width * 0.84f, y + height * 0.36f, height * 0.16f, 1.0f);
   /* Its first letter, in capitals if it is a plain one. */
   size_t length = 0;
   const uint32_t code = vm_utf8_next(item->name, SIZE_MAX, &length);
   const char capital = (char) (code >= 'a' && code <= 'z' ? code - 'a' + 'A' : code);
   vm_canvas_text(canvas, cx, centred(cy, style), style, VM_TEXT_CENTER, text,
                  code < 0x80u ? &capital : item->name, code < 0x80u ? 1u : length);
}

/* A channel's picture with its middle at (cx, cy), or a tile for one without. */
static void
draw_picture(vm_canvas *canvas, const menu_item *item, float cx, float cy, float scale)
{
   const float width = (float) MENU_PICTURE_WIDTH * scale;
   const float height = (float) MENU_PICTURE_HEIGHT * scale;
   const vm_area area = { cx - width * 0.5f, cy - height * 0.5f, width, height };
   const vm_area tile = { area.x - 3.0f, area.y - 3.0f, width + 6.0f, height + 6.0f };
   if (item->has_icon) {
      vm_canvas_round_rect(canvas, &tile, 9.0f, 0.0f, vm_color_hex(INK, 0.85f),
                           vm_color_hex(INK, 0.85f));
      vm_canvas_image(canvas, &area, item->icon_uv, vm_color_hex(0xFFFFFFu, 1.0f));
      return;
   }
   const char *kind = item->tab == MENU_PAGE_WADS   ? "WAD"
                      : item->tab == MENU_TAB_DISCS ? "Disc"
                                                    : "WiiWare";
   const vm_text_style style = { 26.0f * scale, true };
   vm_canvas_round_rect(canvas, &tile, 9.0f, 0.0f, vm_color_hex(0x4C8FA3u, 1.0f),
                        vm_color_hex(0x2A6276u, 1.0f));
   vm_canvas_text(canvas, cx, centred(cy, style), style, VM_TEXT_CENTER,
                  vm_color_hex(0xFFFFFFu, 0.96f), kind, SIZE_MAX);
}

/* How well an app runs: a coloured label with its middle at (x, y). The word
 * says it too, so the colours need not be told apart. */
static void
draw_rating(vm_canvas *canvas, const compat_entry *rating, float x, float y)
{
   static const uint32_t colors[] = { 0x4B6F7Du, 0xB23A3Au, 0x9A5B00u, 0x1C7F4Eu };
   const vm_text_style style = { 20.0f, true };
   const uint32_t color = colors[rating->status];
   const vm_area shape = { x - MENU_RATING_WIDTH * 0.5f, y - 15.0f, MENU_RATING_WIDTH, 30.0f };
   vm_canvas_round_rect(canvas, &shape, 15.0f, 0.0f, vm_color_hex(color, 1.0f),
                        vm_color_hex(color, 1.0f));
   vm_canvas_round_frame(canvas, &shape, 15.0f, 1.5f, vm_color_hex(0xFFFFFFu, 0.35f));
   vm_canvas_text(canvas, x, centred(y, style), style, VM_TEXT_CENTER,
                  vm_color_hex(0xFFFFFFu, 1.0f), compat_status_name(rating->status), SIZE_MAX);
}

static void
draw_row(vm_canvas *canvas, const menu_item *item, float height, float y, bool selected)
{
   const float middle = y + height * 0.5f;
   float right = MENU_ROW_LEFT + MENU_ROW_WIDTH - 28.0f;
   const float text_x = MENU_ROW_LEFT + (item->tab != MENU_TAB_SD ? 208.0f : 200.0f);
   const vm_color strong = selected ? vm_color_hex(INK, 1.0f) : vm_color_hex(0xFFFFFFu, 1.0f);
   const vm_color soft = selected ? vm_color_hex(INK_SOFT, 1.0f) : vm_color_hex(SOFT_TEXT, 1.0f);
   const float icon_x = MENU_ROW_LEFT + 18.0f + 80.0f;
   if (item->tab != MENU_TAB_SD) {
      draw_picture(canvas, item, icon_x, middle, 1.0f);
   } else {
      draw_icon(canvas, item, icon_x - 80.0f, middle - 30.0f, 1.25f);
   }

   if (item->rating) {
      const float x = MENU_ROW_LEFT + MENU_ROW_WIDTH - 20.0f - MENU_RATING_WIDTH * 0.5f;
      const bool speed = item->rating->speed[0] != '\0';
      draw_rating(canvas, item->rating, x, speed ? middle - 14.0f : middle);
      if (speed) {
         vm_canvas_text_fit(canvas, x, middle + 25.0f, s_small, VM_TEXT_CENTER, soft,
                            item->rating->speed, MENU_RATING_WIDTH);
      }
      right -= MENU_RATING_WIDTH + 20.0f;
   }

   /* Alone on the row, the name goes in the middle. */
   const bool alone = item->summary[0] == '\0' && item->author[0] == '\0';
   const float name_y = alone ? centred(middle, s_name) : middle - 5.0f;
   const float second_y = middle + 25.0f;
   float name_right = right;
   if (item->version[0] != '\0') {
      name_right -= 28.0f + vm_canvas_text_fit(canvas, right, name_y, s_small, VM_TEXT_RIGHT,
                                               soft, item->version, 200.0f);
   }
   vm_canvas_text_fit(canvas, text_x, name_y, s_name, VM_TEXT_LEFT, strong, item->name,
                      name_right - text_x);
   float second_right = right;
   if (item->author[0] != '\0') {
      second_right -= 28.0f + vm_canvas_text_fit(canvas, right, second_y, s_small,
                                                 VM_TEXT_RIGHT, soft, item->author, 250.0f);
   }
   vm_canvas_text_fit(canvas, text_x, second_y, s_small, VM_TEXT_LEFT, soft, item->summary,
                      second_right - text_x);
}

static void
draw_list(vm_canvas *canvas, const menu *menu)
{
   uint32_t first;
   uint32_t end;
   menu_visible_rows(menu, &first, &end);
   const float step = menu_row_step(menu->tab);
   const float height = menu_row_height(menu->tab);
   vm_canvas_clip(canvas, &menu_list_area);

   const float origin = menu_list_area.y + MENU_LIST_MARGIN - menu->scroll;
   for (uint32_t i = first; i < end; i++) {
      const vm_area row = { MENU_ROW_LEFT, origin + (float) i * step, MENU_ROW_WIDTH,
                            height };
      vm_canvas_round_rect(canvas, &row, 16.0f, 0.0f, vm_color_hex(0x0A4155u, 0.62f),
                           vm_color_hex(0x062F40u, 0.62f));
      vm_canvas_round_frame(canvas, &row, 16.0f, 1.5f, vm_color_hex(0x7CC4D2u, 0.22f));
   }

   /* The selection slides from row to row. */
   const vm_area bar = { MENU_ROW_LEFT, origin + menu->highlight, MENU_ROW_WIDTH,
                         height };
   const vm_area glow = { bar.x - 2.0f, bar.y - 2.0f, bar.width + 4.0f, bar.height + 4.0f };
   const float pulse = 0.38f + 0.10f * swing(menu->time, 3.2f, 0.0f);
   vm_canvas_round_rect(canvas, &glow, 20.0f, 16.0f, vm_color_hex(0x9BE6F0u, pulse),
                        vm_color_hex(0x9BE6F0u, pulse));
   vm_canvas_round_rect(canvas, &bar, 16.0f, 0.0f, vm_color_hex(0xF6FCFDu, 1.0f),
                        vm_color_hex(0xCDEAEFu, 1.0f));
   vm_canvas_round_frame(canvas, &bar, 16.0f, 3.0f, vm_color_hex(DOLPHIN, 1.0f));

   for (uint32_t i = first; i < end; i++) {
      const float y = origin + (float) i * step;
      /* Dark text as soon as most of the bar is under the row. */
      const bool under = fabsf((float) i * step - menu->highlight) <
                         step * 0.5f;
      draw_row(canvas, &menu->items[i], height, y, under);
   }
   vm_canvas_clip(canvas, NULL);

   const float whole =
      (float) menu->count * step + 2.0f * MENU_LIST_MARGIN - MENU_ROW_GAP;
   if (whole > menu_list_area.height) {
      const vm_area track = { 1212.0f, menu_list_area.y + 12.0f, 8.0f,
                              menu_list_area.height - 24.0f };
      float length = track.height * menu_list_area.height / whole;
      length = length < 48.0f ? 48.0f : length;
      const float share = menu->scroll / (whole - menu_list_area.height);
      const vm_area thumb = { track.x, track.y + (track.height - length) * share, track.width,
                              length };
      vm_canvas_round_rect(canvas, &track, 4.0f, 0.0f, vm_color_hex(INK, 0.45f),
                           vm_color_hex(INK, 0.45f));
      vm_canvas_round_rect(canvas, &thumb, 4.0f, 0.0f, vm_color_hex(FOAM, 0.9f),
                           vm_color_hex(FOAM, 0.9f));
   }
}

/* What to do about a list with nothing in it. */
static void
draw_empty(vm_canvas *canvas, const menu *menu)
{
   static const struct
   {
      const char *title;
      const char *before;
      const char *path;
      const char *after;
   } texts[MENU_LISTS] = {
      { "No channels yet", "To install one from a WAD, press Y,", "or - on a Wii Remote.", "" },
      { "No homebrew yet", "Copy apps to", "sd:/wiiu/vm/sd/apps/<name>/boot.dol",
        "Then press B to look again." },
      { "No discs yet", "Copy ISO or WBFS images of your own discs to", "sd:/wiiu/vm/discs",
        "or usb:/wbfs, then press B to look again." },
      { "No WADs here", "Copy WADs of your own channels to", "sd:/wiiu/vm/wads",
        "Then open this page again." },
   };
   const menu_tab tab = menu->tab;
   const bool looking = tab == MENU_PAGE_WADS && menu->looking;
   const vm_area panel = { 190.0f, 176.0f, 900.0f, 344.0f };
   vm_canvas_round_rect(canvas, &panel, 28.0f, 0.0f, vm_color_hex(0x0A4155u, 0.78f),
                        vm_color_hex(0x062F40u, 0.78f));
   const float cx = MENU_WIDTH * 0.5f;
   draw_bubble(canvas, cx, 246.0f, 38.0f, 1.3f);
   draw_bubble(canvas, cx + 56.0f, 270.0f, 17.0f, 1.3f);
   draw_bubble(canvas, cx - 50.0f, 222.0f, 12.0f, 1.3f);
   const vm_color white = vm_color_hex(0xFFFFFFu, 1.0f);
   const vm_color soft = vm_color_hex(SOFT_TEXT, 1.0f);
   vm_canvas_text(canvas, cx, 346.0f, s_heading, VM_TEXT_CENTER, white,
                  looking ? "Looking for WADs" : texts[tab].title, SIZE_MAX);
   if (looking) {
      return;
   }
   vm_canvas_text(canvas, cx, 400.0f, s_body, VM_TEXT_CENTER, soft, texts[tab].before,
                  SIZE_MAX);
   vm_canvas_text(canvas, cx, 434.0f, s_body, VM_TEXT_CENTER, white, texts[tab].path, SIZE_MAX);
   vm_canvas_text(canvas, cx, 474.0f, s_body, VM_TEXT_CENTER, soft, texts[tab].after, SIZE_MAX);
}

/* A button's picture and what it does; returns where the next one goes. */
static float
draw_hint(vm_canvas *canvas, float x, const char *button, const char *text)
{
   const vm_text_style style = { 21.0f, true };
   const float label = vm_text_width(canvas->font, style, button, SIZE_MAX);
   const float height = 34.0f;
   const float width = label + 20.0f > height ? label + 20.0f : height;
   const vm_area shape = { x, MENU_HINTS_Y - height * 0.5f, width, height };
   vm_canvas_round_rect(canvas, &shape, height * 0.5f, 0.0f, vm_color_hex(FOAM, 0.95f),
                        vm_color_hex(0xBFE2E8u, 0.95f));
   vm_canvas_text(canvas, x + width * 0.5f, centred(MENU_HINTS_Y, style), style, VM_TEXT_CENTER,
                  vm_color_hex(INK, 1.0f), button, SIZE_MAX);
   x += width + 10.0f;
   vm_canvas_text(canvas, x, centred(MENU_HINTS_Y, s_small), s_small, VM_TEXT_LEFT,
                  vm_color_hex(0xFFFFFFu, 0.95f), text, SIZE_MAX);
   return x + vm_text_width(canvas->font, s_small, text, SIZE_MAX) + 36.0f;
}

static void
draw_hints(vm_canvas *canvas, const menu *menu)
{
   const vm_color clear = vm_color_hex(0x04202Du, 0.0f);
   const vm_color dark = vm_color_hex(0x04202Du, 0.75f);
   const vm_area shade = { 0.0f, 612.0f, MENU_WIDTH, MENU_HEIGHT - 612.0f };
   vm_canvas_rect(canvas, &shade, clear, clear, dark, dark);

   float x = MENU_ROW_LEFT;
   if (menu->view == MENU_SETTINGS) {
      x = draw_hint(canvas, x, "Left / Right", "Change");
      x = draw_hint(canvas, x, "Y / -", "Reset");
      draw_hint(canvas, x, "B", "Save and go back");
   } else if (menu->view == MENU_DETAILS) {
      x = draw_hint(canvas, x, "A", "Select");
      x = draw_hint(canvas, x, "+", menu->tab == MENU_PAGE_WADS ? "Install" : "Start");
      x = draw_hint(canvas, x, "B", "Back");
      if ((float) menu->line_count * MENU_LINE_STEP > menu_description.height) {
         draw_hint(canvas, x, "Up / Down", "Scroll");
      }
   } else if (menu->view == MENU_LIST) {
      const bool wads = menu->tab == MENU_PAGE_WADS;
      if (menu->count > 0) {
         x = draw_hint(canvas, x, "A", "Details");
         if (!wads) {
            draw_hint(canvas, x, "+", "Start");
         }
      }
      draw_hint(canvas, menu_rescan_hint.x + 14.0f, "B", wads ? "Back" : "Rescan");
      draw_hint(canvas, menu_rescan_hint.x + 190.0f, "Left / Right", "Tabs");
      if (menu->tab == MENU_TAB_NAND) { /* the tab says how many there are */
         draw_hint(canvas, menu_add_hint.x + 14.0f, "Y / -", "Add");
      } else if (menu->count > 0) {
         char place[32];
         snprintf(place, sizeof(place), "%u / %u", (unsigned) menu->selected + 1u,
                  (unsigned) menu->count);
         vm_canvas_text(canvas, 900.0f, centred(MENU_HINTS_Y, s_small), s_small, VM_TEXT_CENTER,
                        vm_color_hex(SOFT_TEXT, 1.0f), place, SIZE_MAX);
      }
   } else if (menu->view == MENU_INSTALLING && !menu->stopping) {
      draw_hint(canvas, x, "B", "Stop");
   }
   if (menu->view == MENU_LIST || menu->view == MENU_DETAILS || menu->view == MENU_SETTINGS) {
      draw_hint(canvas, 1050.0f, "HOME", "Exit");
   }
}

static void
draw_panel_button(vm_canvas *canvas, const vm_area *area, const char *text, bool focused)
{
   const float radius = area->height * 0.5f;
   if (focused) {
      const vm_area glow = { area->x - 2.0f, area->y - 2.0f, area->width + 4.0f,
                             area->height + 4.0f };
      vm_canvas_round_rect(canvas, &glow, radius + 2.0f, 16.0f, vm_color_hex(0x9BE6F0u, 0.4f),
                           vm_color_hex(0x9BE6F0u, 0.4f));
      vm_canvas_round_rect(canvas, area, radius, 0.0f, vm_color_hex(0xF6FCFDu, 1.0f),
                           vm_color_hex(0xCDEAEFu, 1.0f));
      vm_canvas_round_frame(canvas, area, radius, 3.0f, vm_color_hex(DOLPHIN, 1.0f));
   } else {
      vm_canvas_round_rect(canvas, area, radius, 0.0f, vm_color_hex(0x17647Au, 1.0f),
                           vm_color_hex(0x105064u, 1.0f));
   }
   vm_canvas_text(canvas, area->x + area->width * 0.5f,
                  centred(area->y + area->height * 0.5f, s_button), s_button, VM_TEXT_CENTER,
                  focused ? vm_color_hex(INK, 1.0f) : vm_color_hex(0xFFFFFFu, 1.0f), text,
                  SIZE_MAX);
}

/* Wrap the description once, when the details of another program open. */
static const char *
description_of(menu *menu, vm_canvas *canvas, const menu_item *item)
{
   const char *text = item->description[0] != '\0' ? item->description
                      : item->summary[0] != '\0'   ? item->summary
                                                   : "This program has no description.";
   if (menu->lines_of != text) {
      menu->line_count = vm_text_wrap(canvas->font, s_body, text, menu_description.width,
                                      menu->lines, MENU_DESCRIPTION_LINES);
      menu->lines_of = text;
   }
   return text;
}

static void
draw_shade(vm_canvas *canvas, float alpha)
{
   const vm_color dark = vm_color_hex(0x021A25u, alpha);
   const vm_area all = { 0.0f, 0.0f, MENU_WIDTH, MENU_HEIGHT };
   vm_canvas_rect(canvas, &all, dark, dark, dark, dark);
}

static void
draw_details(vm_canvas *canvas, menu *menu)
{
   const menu_item *item = &menu->items[menu->selected];
   const vm_color white = vm_color_hex(0xFFFFFFu, 1.0f);
   const vm_color soft = vm_color_hex(SOFT_TEXT, 1.0f);
   canvas->alpha = menu->details_shown;
   draw_shade(canvas, 0.55f);
   const vm_area shadow = { menu_panel.x, menu_panel.y + 8.0f, menu_panel.width,
                            menu_panel.height };
   vm_canvas_round_rect(canvas, &shadow, 28.0f, 40.0f, vm_color_hex(0x000000u, 0.5f),
                        vm_color_hex(0x000000u, 0.5f));
   vm_canvas_round_rect(canvas, &menu_panel, 28.0f, 0.0f, vm_color_hex(PANEL_TOP, 1.0f),
                        vm_color_hex(PANEL_BOTTOM, 1.0f));
   vm_canvas_round_frame(canvas, &menu_panel, 28.0f, 2.0f, vm_color_hex(0x5FB4C4u, 0.7f));

   const float left = menu_description.x;
   const float right = left + menu_description.width;
   if (item->tab != MENU_TAB_SD) {
      draw_picture(canvas, item, left + 100.0f, 164.0f, 1.06f);
   } else {
      draw_icon(canvas, item, left + 4.0f, 124.0f, 1.5f);
   }
   const float text_x = left + 226.0f;
   vm_canvas_text_fit(canvas, text_x, 154.0f, s_heading, VM_TEXT_LEFT, white, item->name,
                      right - text_x);
   float x = text_x;
   char line[160];
   if (item->version[0] != '\0') {
      snprintf(line, sizeof(line), "Version %s", item->version);
      x += vm_canvas_text_fit(canvas, x, 194.0f, s_body, VM_TEXT_LEFT, soft, line, 300.0f) +
           32.0f;
   }
   if (item->author[0] != '\0') {
      snprintf(line, sizeof(line), "by %s", item->author);
      vm_canvas_text_fit(canvas, x, 194.0f, s_body, VM_TEXT_LEFT, soft, line, right - x);
   }
   float location_right = right;
   if (item->rating) {
      const compat_entry *rating = item->rating;
      line[0] = '\0';
      if (rating->speed[0] != '\0') {
         snprintf(line, sizeof(line), "%s speed", rating->speed);
      }
      if (rating->build[0] != '\0') {
         const size_t used = strlen(line);
         snprintf(line + used, sizeof(line) - used, "%sTucuxi %s", used > 0 ? ", " : "",
                  rating->build);
      }
      if (line[0] != '\0') {
         location_right -= 14.0f + vm_canvas_text_fit(canvas, right, 246.0f, s_small,
                                                      VM_TEXT_RIGHT, soft, line, 360.0f);
      }
      draw_rating(canvas, rating, location_right - MENU_RATING_WIDTH * 0.5f, 238.0f);
      location_right -= MENU_RATING_WIDTH + 24.0f;
   }
   vm_canvas_text_fit(canvas, left, 246.0f, s_small, VM_TEXT_LEFT, vm_color_hex(0x8CC3CFu, 1.0f),
                      item->location, location_right - left);
   const vm_area divider = { left, 264.0f, menu_description.width, 2.0f };
   vm_canvas_rect(canvas, &divider, vm_color_hex(0x5FB4C4u, 0.6f), vm_color_hex(0x5FB4C4u, 0.1f),
                  vm_color_hex(0x5FB4C4u, 0.6f), vm_color_hex(0x5FB4C4u, 0.1f));

   const char *text = description_of(menu, canvas, item);
   vm_canvas_clip(canvas, &menu_description);
   for (uint32_t i = 0; i < menu->line_count; i++) {
      const float top = menu_description.y + (float) i * MENU_LINE_STEP - menu->details_scroll;
      if (top + MENU_LINE_STEP <= menu_description.y ||
          top >= menu_description.y + menu_description.height) {
         continue;
      }
      vm_canvas_text(canvas, left, centred(top + MENU_LINE_STEP * 0.5f, s_body), s_body,
                     VM_TEXT_LEFT, white, text + menu->lines[i].start, menu->lines[i].length);
   }
   vm_canvas_clip(canvas, NULL);
   const float whole = (float) menu->line_count * MENU_LINE_STEP;
   if (whole > menu_description.height) {
      const float length = menu_description.height * menu_description.height / whole;
      const float share = menu->details_scroll / (whole - menu_description.height);
      const vm_area thumb = { right + 16.0f,
                              menu_description.y + (menu_description.height - length) * share,
                              6.0f, length };
      vm_canvas_round_rect(canvas, &thumb, 3.0f, 0.0f, vm_color_hex(FOAM, 0.85f),
                           vm_color_hex(FOAM, 0.85f));
   }
   const vm_area start = menu_button_area(item->tab, MENU_BUTTON_START);
   const vm_area settings = menu_button_area(item->tab, MENU_BUTTON_SETTINGS);
   const vm_area back = menu_button_area(item->tab, MENU_BUTTON_BACK);
   draw_panel_button(canvas, &start, item->action ? item->action : "Start",
                     menu->focused == MENU_BUTTON_START);
   if (item->tab != MENU_PAGE_WADS) {
      draw_panel_button(canvas, &settings, "Settings", menu->focused == MENU_BUTTON_SETTINGS);
   }
   draw_panel_button(canvas, &back, "Back", menu->focused == MENU_BUTTON_BACK);
   canvas->alpha = 1.0f;
}

static void
draw_setting(vm_canvas *canvas, const menu *menu, uint32_t key, float top)
{
   const vm_area row = { MENU_SETTING_LEFT, top + 2.0f, MENU_SETTING_WIDTH,
                         MENU_SETTING_STEP - 4.0f };
   const bool selected = key == menu->setting;
   const bool own = !wii_config_equal(&menu->settings, &menu->general, key);
   if (selected) {
      vm_canvas_round_rect(canvas, &row, 12.0f, 0.0f, vm_color_hex(0xF6FCFDu, 1.0f),
                           vm_color_hex(0xCDEAEFu, 1.0f));
      vm_canvas_round_frame(canvas, &row, 12.0f, 3.0f, vm_color_hex(DOLPHIN, 1.0f));
   }
   const vm_color ink = selected ? vm_color_hex(INK, 1.0f) : vm_color_hex(0xFFFFFFu, 1.0f);
   /* The title's own values stand out from the general ones. */
   const vm_color value_ink = selected ? ink : vm_color_hex(own ? 0xFFFFFFu : SOFT_TEXT, 1.0f);
   const float middle = top + 0.5f * MENU_SETTING_STEP;
   if (own) {
      vm_canvas_disc(canvas, MENU_SETTING_LEFT + 18.0f, middle, 5.0f,
                     vm_color_hex(selected ? DOLPHIN : 0x9BE6F0u, 1.0f),
                     vm_color_hex(selected ? DOLPHIN : 0x9BE6F0u, 1.0f));
   }
   vm_canvas_text_fit(canvas, MENU_SETTING_LEFT + 36.0f, centred(middle, s_body), s_body,
                      VM_TEXT_LEFT, ink, wii_config_label(key),
                      MENU_VALUE_LEFT - MENU_SETTING_LEFT - 48.0f);
   char value[32];
   wii_config_value(&menu->settings, key, value, sizeof(value));
   vm_canvas_text(canvas, MENU_VALUE_LEFT + 0.5f * MENU_VALUE_WIDTH, centred(middle, s_body),
                  s_body, VM_TEXT_CENTER, value_ink, value, SIZE_MAX);
   vm_canvas_text(canvas, MENU_VALUE_LEFT + 0.5f * MENU_ARROW_WIDTH, centred(middle, s_name),
                  s_name, VM_TEXT_CENTER, value_ink, "<", SIZE_MAX);
   vm_canvas_text(canvas, MENU_VALUE_LEFT + MENU_VALUE_WIDTH - 0.5f * MENU_ARROW_WIDTH,
                  centred(middle, s_name), s_name, VM_TEXT_CENTER, value_ink, ">", SIZE_MAX);
}

static void
draw_settings(vm_canvas *canvas, const menu *menu)
{
   const vm_color soft = vm_color_hex(SOFT_TEXT, 1.0f);
   draw_shade(canvas, 0.55f);
   vm_canvas_round_rect(canvas, &menu_panel, 28.0f, 0.0f, vm_color_hex(PANEL_TOP, 1.0f),
                        vm_color_hex(PANEL_BOTTOM, 1.0f));
   vm_canvas_round_frame(canvas, &menu_panel, 28.0f, 2.0f, vm_color_hex(0x5FB4C4u, 0.7f));
   const float right = MENU_SETTING_LEFT + MENU_SETTING_WIDTH;
   const float used = vm_canvas_text_fit(canvas, MENU_SETTING_LEFT, 146.0f, s_heading,
                                         VM_TEXT_LEFT, vm_color_hex(0xFFFFFFu, 1.0f), "Settings",
                                         300.0f);
   vm_canvas_text_fit(canvas, right, 144.0f, s_body, VM_TEXT_RIGHT, soft,
                      menu->items[menu->selected].name, MENU_SETTING_WIDTH - used - 32.0f);

   vm_canvas_clip(canvas, &menu_settings_area);
   const uint32_t keys = wii_config_keys();
   for (uint32_t key = 0; key < keys; key++) {
      const float top = menu_settings_area.y + menu_setting_top(key) - menu->settings_scroll;
      const char *heading = wii_config_heading(key);
      if (top - MENU_SETTING_STEP >= menu_settings_area.y + menu_settings_area.height ||
          top + MENU_SETTING_STEP <= menu_settings_area.y) {
         continue;
      }
      if (heading) {
         vm_canvas_text(canvas, MENU_SETTING_LEFT, top - 14.0f, s_small, VM_TEXT_LEFT,
                        vm_color_hex(0x9BE6F0u, 1.0f), heading, SIZE_MAX);
      }
      draw_setting(canvas, menu, key, top);
   }
   vm_canvas_clip(canvas, NULL);

   const float whole = menu_setting_top(keys - 1u) + MENU_SETTING_STEP;
   if (whole > menu_settings_area.height) {
      const float length = menu_settings_area.height * menu_settings_area.height / whole;
      const float share = menu->settings_scroll / (whole - menu_settings_area.height);
      const vm_area thumb = { right + 16.0f,
                              menu_settings_area.y + (menu_settings_area.height - length) * share,
                              6.0f, length };
      vm_canvas_round_rect(canvas, &thumb, 3.0f, 0.0f, vm_color_hex(FOAM, 0.85f),
                           vm_color_hex(FOAM, 0.85f));
   }
   vm_canvas_text_fit(canvas, MENU_SETTING_LEFT, centred(MENU_HELP_Y, s_small), s_small,
                      VM_TEXT_LEFT, soft, wii_config_help(menu->setting), MENU_SETTING_WIDTH);
}

static void
draw_working(vm_canvas *canvas, const menu *menu)
{
   const bool installing = menu->view == MENU_INSTALLING;
   draw_shade(canvas, 0.72f);
   const vm_area panel = { 290.0f, 250.0f, 700.0f, 220.0f };
   vm_canvas_round_rect(canvas, &panel, 28.0f, 0.0f, vm_color_hex(PANEL_TOP, 1.0f),
                        vm_color_hex(PANEL_BOTTOM, 1.0f));
   vm_canvas_round_frame(canvas, &panel, 28.0f, 2.0f, vm_color_hex(0x5FB4C4u, 0.7f));
   const float cx = MENU_WIDTH * 0.5f;
   for (uint32_t i = 0; i < 3u; i++) {
      const float lift = swing(menu->time, 1.4f, -0.16f * (float) i);
      draw_bubble(canvas, cx + 46.0f * ((float) i - 1.0f), 312.0f - 9.0f * lift, 15.0f, 1.5f);
   }
   vm_canvas_text(canvas, cx, 384.0f, s_body, VM_TEXT_CENTER, vm_color_hex(SOFT_TEXT, 1.0f),
                  !installing ? "Starting" : menu->stopping ? "Stopping" : "Installing", SIZE_MAX);
   vm_canvas_text_fit(canvas, cx, installing ? 420.0f : 428.0f, s_name, VM_TEXT_CENTER, vm_color_hex(0xFFFFFFu, 1.0f),
                      menu->items[menu->selected].name, panel.width - 64.0f);
   if (installing) {
      const uint32_t percent = menu->percent < 100u ? menu->percent : 100u;
      const vm_area track = { panel.x + 48.0f, 440.0f, panel.width - 96.0f, 12.0f };
      vm_area done = track;
      done.width = 12.0f + (track.width - 12.0f) * (float) percent / 100.0f;
      vm_canvas_round_rect(canvas, &track, 6.0f, 0.0f, vm_color_hex(INK, 0.6f),
                           vm_color_hex(INK, 0.6f));
      vm_canvas_round_rect(canvas, &done, 6.0f, 0.0f, vm_color_hex(FOAM, 1.0f),
                           vm_color_hex(0x9BE6F0u, 1.0f));
   }
}

void
menu_draw(menu *menu, vm_canvas *canvas, const menu_images *images)
{
   const bool working = menu->view == MENU_STARTING || menu->view == MENU_INSTALLING;
   draw_water(canvas, menu->time);
   draw_header(canvas, menu, images);
   if (menu->count == 0) {
      draw_empty(canvas, menu);
   } else {
      draw_list(canvas, menu);
   }
   if (menu->view == MENU_LIST) {
      draw_message(canvas, menu);
   }
   if (menu->count > 0 && menu->view == MENU_SETTINGS) {
      draw_settings(canvas, menu);
   } else if (menu->count > 0 && menu->details_shown > 0.0f && !working) {
      draw_details(canvas, menu);
   }
   if (menu->count > 0 && menu->view == MENU_INSTALLING) { /* its hint is not in the shade */
      draw_working(canvas, menu);
   }
   draw_hints(canvas, menu);
   if (menu->count > 0 && menu->view == MENU_STARTING) {
      draw_working(canvas, menu);
   }
}
