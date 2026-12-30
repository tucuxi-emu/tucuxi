/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file preview.c
 * @brief Draw the menu to PNG files on the host, with made-up programs.
 *
 *   menu_preview <font.ttf> <logo.png> <output folder>
 *
 * Runs the launcher's own menu.c, menu_draw.c and the lib/ canvas, and draws
 * the triangles in software as the GPU would. Only the font differs from the
 * console's, which uses the system's.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <png.h>

#include "../source/menu.h"
#include "vm/overlay.h"
#include "vm/png.h"
#include "vm/ttf.h"

#define GLYPH_SIDE 1024u
#define IMAGE_WIDTH 1024u
#define IMAGE_HEIGHT 840u
#define MAX_VERTICES 48000u

static uint8_t s_glyphs[GLYPH_SIDE * GLYPH_SIDE];
static uint8_t s_images[IMAGE_WIDTH * IMAGE_HEIGHT * 4u];
static vm_canvas_vertex s_vertices[MAX_VERTICES];
static vm_ttf s_ttf;
static vm_canvas s_canvas;
static menu s_menu;
static menu_images s_menu_images;
static uint32_t s_most_vertices;

static float
texel(vm_canvas_source source, int x, int y, unsigned component)
{
   const int width = source == VM_CANVAS_GLYPHS ? (int) GLYPH_SIDE : (int) IMAGE_WIDTH;
   const int height = source == VM_CANVAS_GLYPHS ? (int) GLYPH_SIDE : (int) IMAGE_HEIGHT;
   x = x < 0 ? 0 : x >= width ? width - 1 : x;
   y = y < 0 ? 0 : y >= height ? height - 1 : y;
   if (source == VM_CANVAS_GLYPHS) {
      return component == 3u ? (float) s_glyphs[y * width + x] / 255.0f : 1.0f;
   }
   return (float) s_images[(y * width + x) * 4 + (int) component] / 255.0f;
}

static void
sample(vm_canvas_source source, float u, float v, float out[4])
{
   const float width = source == VM_CANVAS_GLYPHS ? GLYPH_SIDE : IMAGE_WIDTH;
   const float height = source == VM_CANVAS_GLYPHS ? GLYPH_SIDE : IMAGE_HEIGHT;
   const float x = u * width - 0.5f;
   const float y = v * height - 0.5f;
   const int x0 = (int) floorf(x);
   const int y0 = (int) floorf(y);
   const float fx = x - (float) x0;
   const float fy = y - (float) y0;
   for (unsigned c = 0; c < 4; c++) {
      const float top = texel(source, x0, y0, c) * (1.0f - fx) + texel(source, x0 + 1, y0, c) * fx;
      const float low =
         texel(source, x0, y0 + 1, c) * (1.0f - fx) + texel(source, x0 + 1, y0 + 1, c) * fx;
      out[c] = top * (1.0f - fy) + low * fy;
   }
}

static double
edge(const vm_canvas_vertex *a, const vm_canvas_vertex *b, double x, double y)
{
   return ((double) b->x - a->x) * (y - a->y) - ((double) b->y - a->y) * (x - a->x);
}

/* A pixel centre on an edge belongs to one of its two triangles only. */
static bool
covers(double value, const vm_canvas_vertex *a, const vm_canvas_vertex *b)
{
   return value > 0.0 || (value == 0.0 && (b->y < a->y || (b->y == a->y && b->x > a->x)));
}

static void
draw_triangle(const vm_canvas_batch *batch, const vm_canvas_vertex *a, const vm_canvas_vertex *b,
              const vm_canvas_vertex *c, float *rgb, uint32_t width)
{
   double area = edge(a, b, c->x, c->y);
   if (area == 0.0) {
      return;
   }
   if (area < 0.0) {
      const vm_canvas_vertex *swap = b;
      b = c;
      c = swap;
      area = -area;
   }
   const float left = fminf(a->x, fminf(b->x, c->x));
   const float right = fmaxf(a->x, fmaxf(b->x, c->x));
   const float top = fminf(a->y, fminf(b->y, c->y));
   const float bottom = fmaxf(a->y, fmaxf(b->y, c->y));
   const int x0 = (int) fmaxf(floorf(left), (float) batch->clip_x);
   const int y0 = (int) fmaxf(floorf(top), (float) batch->clip_y);
   const int x1 = (int) fminf(ceilf(right), (float) (batch->clip_x + batch->clip_width));
   const int y1 = (int) fminf(ceilf(bottom), (float) (batch->clip_y + batch->clip_height));
   for (int y = y0; y < y1; y++) {
      for (int x = x0; x < x1; x++) {
         const double px = x + 0.5;
         const double py = y + 0.5;
         const double wa = edge(b, c, px, py);
         const double wb = edge(c, a, px, py);
         const double wc = edge(a, b, px, py);
         if (!covers(wa, b, c) || !covers(wb, c, a) || !covers(wc, a, b)) {
            continue;
         }
         const float ka = (float) (wa / area);
         const float kb = (float) (wb / area);
         const float kc = (float) (wc / area);
         float t[4];
         sample(batch->source, a->u * ka + b->u * kb + c->u * kc,
                a->v * ka + b->v * kb + c->v * kc, t);
         const float alpha = t[3] * (a->color.a * ka + b->color.a * kb + c->color.a * kc);
         float *pixel = rgb + ((size_t) y * width + (size_t) x) * 3u;
         const float red = t[0] * (a->color.r * ka + b->color.r * kb + c->color.r * kc);
         const float green = t[1] * (a->color.g * ka + b->color.g * kb + c->color.g * kc);
         const float blue = t[2] * (a->color.b * ka + b->color.b * kb + c->color.b * kc);
         pixel[0] += (red - pixel[0]) * alpha;
         pixel[1] += (green - pixel[1]) * alpha;
         pixel[2] += (blue - pixel[2]) * alpha;
      }
   }
}

/* The canvas as RGBA bytes; the caller frees them. */
static uint8_t *
render(const vm_canvas *canvas)
{
   const size_t pixels = (size_t) canvas->width * canvas->height;
   float *rgb = calloc(pixels * 3u, sizeof(float));
   uint8_t *out = malloc(pixels * 4u);
   if (!rgb || !out) {
      abort();
   }
   for (uint32_t i = 0; i < canvas->batch_count; i++) {
      const vm_canvas_batch *batch = &canvas->batches[i];
      for (uint32_t v = 0; v < batch->count; v += 3u) {
         const vm_canvas_vertex *t = canvas->vertices + batch->first + v;
         draw_triangle(batch, &t[0], &t[1], &t[2], rgb, canvas->width);
      }
   }
   for (size_t i = 0; i < pixels; i++) {
      for (unsigned c = 0; c < 3; c++) {
         out[i * 4u + c] = (uint8_t) (fminf(fmaxf(rgb[i * 3u + c], 0.0f), 1.0f) * 255.0f + 0.5f);
      }
      out[i * 4u + 3u] = 255;
   }
   free(rgb);
   return out;
}

static void
save(const char *folder, const char *name, uint32_t width, uint32_t height)
{
   char path[1024];
   snprintf(path, sizeof(path), "%s/%s_%ux%u.png", folder, name, width, height);
   vm_ttf_begin_frame(&s_ttf);
   vm_canvas_begin(&s_canvas, &s_ttf.font, width, height, MENU_WIDTH, MENU_HEIGHT);
   menu_draw(&s_menu, &s_canvas, &s_menu_images);
   if (s_canvas.used > s_most_vertices) {
      s_most_vertices = s_canvas.used;
   }
   uint8_t *pixels = render(&s_canvas);
   png_image image;
   memset(&image, 0, sizeof(image));
   image.version = PNG_IMAGE_VERSION;
   image.width = width;
   image.height = height;
   image.format = PNG_FORMAT_RGBA;
   const bool ok = png_image_write_to_file(&image, path, 0, pixels, 0, NULL) != 0;
   free(pixels);
   printf("%s %s vertices=%u draws=%u dropped=%u\n", ok ? "wrote" : "FAILED", path,
          s_canvas.used, s_canvas.batch_count, s_canvas.dropped);
}

static void *
load(const char *path, size_t *size)
{
   FILE *file = fopen(path, "rb");
   if (!file) {
      fprintf(stderr, "cannot open %s\n", path);
      exit(1);
   }
   fseek(file, 0, SEEK_END);
   *size = (size_t) ftell(file);
   rewind(file);
   void *data = malloc(*size);
   if (!data || fread(data, 1, *size, file) != *size) {
      exit(1);
   }
   fclose(file);
   return data;
}

static void
put_image(const uint8_t *rgba, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
          float uv[4])
{
   for (uint32_t row = 0; row < height; row++) {
      memcpy(s_images + ((size_t) (y + row) * IMAGE_WIDTH + x) * 4u, rgba + row * width * 4u,
             width * 4u);
   }
   uv[0] = (float) x / IMAGE_WIDTH;
   uv[1] = (float) y / IMAGE_HEIGHT;
   uv[2] = (float) (x + width) / IMAGE_WIDTH;
   uv[3] = (float) (y + height) / IMAGE_HEIGHT;
}

/* An icon for a made-up program: its title on two colours. */
static void
make_icon(menu_item *item, uint32_t slot, const char *title, uint32_t top, uint32_t bottom)
{
   const vm_area all = { 0.0f, 0.0f, 128.0f, 48.0f };
   const vm_text_style style = { 21.0f, true };
   vm_canvas_begin(&s_canvas, &s_ttf.font, 128, 48, 128.0f, 48.0f);
   vm_canvas_rect(&s_canvas, &all, vm_color_hex(top, 1.0f), vm_color_hex(top, 1.0f),
                  vm_color_hex(bottom, 1.0f), vm_color_hex(bottom, 1.0f));
   vm_canvas_disc(&s_canvas, 112.0f, 8.0f, 26.0f, vm_color_hex(0xFFFFFFu, 0.25f),
                  vm_color_hex(0xFFFFFFu, 0.12f));
   vm_canvas_text(&s_canvas, 64.0f, 31.0f, style, VM_TEXT_CENTER, vm_color_hex(0xFFFFFFu, 1.0f),
                  title, SIZE_MAX);
   uint8_t *pixels = render(&s_canvas);
   put_image(pixels, (slot % 7u) * 130u, 136u + (slot / 7u) * 50u, 128, 48, item->icon_uv);
   item->has_icon = true;
   free(pixels);
}

/* A picture for a made-up channel. */
static void
make_picture(menu_item *item, uint32_t slot, const char *title, uint32_t top, uint32_t bottom)
{
   const vm_area all = { 0.0f, 0.0f, 170.0f, 96.0f };
   const vm_text_style style = { 24.0f, true };
   vm_canvas_begin(&s_canvas, &s_ttf.font, MENU_PICTURE_WIDTH, MENU_PICTURE_HEIGHT, 170.0f, 96.0f);
   vm_canvas_rect(&s_canvas, &all, vm_color_hex(top, 1.0f), vm_color_hex(top, 1.0f),
                  vm_color_hex(bottom, 1.0f), vm_color_hex(bottom, 1.0f));
   vm_canvas_disc(&s_canvas, 134.0f, 26.0f, 14.0f, vm_color_hex(0xFFF3C4u, 1.0f),
                  vm_color_hex(0xFFE08Au, 1.0f));
   vm_canvas_text(&s_canvas, 85.0f, 60.0f, style, VM_TEXT_CENTER, vm_color_hex(0xFFFFFFu, 1.0f),
                  title, SIZE_MAX);
   uint8_t *pixels = render(&s_canvas);
   put_image(pixels, slot * 172u, 640u, MENU_PICTURE_WIDTH, MENU_PICTURE_HEIGHT, item->icon_uv);
   item->has_icon = true;
   free(pixels);
}

static const compat_entry s_runs = { .status = COMPAT_RUNS, .speed = "96%", .build = "0.4.0" };
static const compat_entry s_boots = { .status = COMPAT_BOOTS, .speed = "2\xE2\x80\x93" "16%",
                                      .build = "0.4.0" };
static const compat_entry s_broken = { .status = COMPAT_BROKEN, .build = "0.4.0" };
static const compat_entry s_untested = { .status = COMPAT_UNTESTED };

static menu_item s_items[] = {
   { .name = "Harbor Lights", .version = "", .author = "", .description = "",
     .tab = MENU_TAB_NAND, .channel = true, .summary = "Installed title (WiiWare)",
     .location = "NAND title WXAE" },
   { .name = "Paper Boats", .version = "", .author = "", .description = "",
     .tab = MENU_TAB_NAND, .channel = true, .summary = "Installed title (WiiWare)",
     .location = "NAND title WXBE" },
   { .name = "Bubble Harbor", .version = "1.4", .author = "Example Author",
     .summary = "Match three bubbles before the tide comes in", .tab = MENU_TAB_SD, .app = true,
     .location = "sd:/apps/bubbleharbor", .rating = &s_runs,
     .description = "In Tucuxi: Plays well, with sound.\n\nBubble Harbor is a puzzle game for one or two players.\n\n"
                    "Aim with the D-pad or the pointer, and launch bubbles to match three of "
                    "a colour. The tide rises every minute; clear the harbor before the water "
                    "reaches the lighthouse.\n\nControls:\n  A - launch\n  B - swap bubble\n"
                    "  + - pause\n  HOME - back to the menu\n\nThanks to everyone who tested "
                    "the early versions." },
   { .name = "Card Table", .version = "0.9 beta", .author = "Sample Team", .tab = MENU_TAB_SD, .app = true,
     .summary = "Five patience games", .description = "", .location = "sd:/apps/cardtable",
     .rating = &s_untested },
   { .name = "Lantern", .version = "", .author = "", .summary = "", .description = "",
     .tab = MENU_TAB_SD, .app = true, .location = "sd:/apps/lantern", .rating = &s_broken },
   { .name = "Moonlight Racer: The Very Long Subtitle Edition With Extra Tracks and Mirrors",
     .version = "2026.12.01-nightly", .author = "The Long Named Homebrew Collective",
     .tab = MENU_TAB_SD, .app = true, .description = "",
     .summary = "A summary that is much too long for one line and has to be cut somewhere "
                "sensible, before it meets the author",
     .location = "sd:/apps/moonlight", .rating = &s_boots },
   { .name = "Pocket Synth", .version = "3.0", .author = "Example Author", .tab = MENU_TAB_SD, .app = true,
     .summary = "Eight voices and a step sequencer", .description = "",
     .location = "sd:/apps/pocketsynth", .rating = &s_runs },
   { .name = "River Chess", .version = "1.1", .author = "Sample Team", .tab = MENU_TAB_SD, .app = true,
     .summary = "Play against the computer or a friend", .description = "",
     .location = "sd:/apps/riverchess" },
   { .name = "Tile Sketch", .version = "0.3", .author = "Example Author", .tab = MENU_TAB_SD, .app = true,
     .summary = "Pixel art on the TV", .description = "", .location = "sd:/apps/tilesketch" },
   { .name = "console_demo.dol", .version = "", .author = "", .description = "",
     .tab = MENU_TAB_SD,
     .summary = "Program in sd:/wiiu/vm", .location = "sd:/wiiu/vm/console_demo.dol" },
   { .name = "wpad_test.dol", .version = "", .author = "", .description = "",
     .tab = MENU_TAB_SD,
     .summary = "Program in sd:/wiiu/vm", .location = "sd:/wiiu/vm/wpad_test.dol" },
   { .name = "Paper Lighthouse (Europe)", .version = "", .author = "", .tab = MENU_TAB_DISCS,
     .summary = "RPLP01, Europe, 1874 MB", .location = "sd:/wiiu/vm/discs/Paper Lighthouse (Europe).wbfs",
     .description = "On the disc: PAPER LIGHTHOUSE\nDisc 1, version 0" },
   { .name = "half_a_disc", .version = "", .author = "", .tab = MENU_TAB_DISCS,
     .summary = "Cannot be started: part of the image is missing", .description = "",
     .location = "sd:/wiiu/vm/discs/half_a_disc.wbfs" },
   { .name = "Harbor Lights", .version = "", .author = "", .tab = MENU_PAGE_WADS, .channel = true,
     .summary = "Installed, version 1; the WAD has another", .action = "Change version",
     .location = "sd:/wiiu/vm/wads/harbor.wad",
     .description = "WXAE, version 2, 14 MB. Version 1 is installed.\n\nInstalling replaces the "
                    "channel and keeps its saves." },
   { .name = "Kite Season", .version = "", .author = "", .tab = MENU_PAGE_WADS, .channel = true,
     .summary = "Not installed, 38 MB", .action = "Install",
     .location = "sd:/wiiu/vm/wads/Kite Season.wad",
     .description = "WXCE, version 1, 38 MB.\n\nIt goes into the Wii's NAND, and is then on the "
                    "NAND tab. The WAD is not needed any more after that." },
   { .name = "half_a_download", .version = "", .author = "", .tab = MENU_PAGE_WADS,
     .summary = "Cannot be installed: not a WAD, or not all of it is there",
     .location = "sd:/wiiu/vm/wads/half_a_download.wad", .description = "" },
};
#define ITEM_COUNT (sizeof(s_items) / sizeof(s_items[0]))

static void
run(uint32_t buttons, float seconds)
{
   menu_input input = { .pressed = buttons };
   menu_update(&s_menu, &input, 0.0f);
   input.pressed = 0;
   for (float t = 0.0f; t < seconds; t += 1.0f / 60.0f) {
      menu_update(&s_menu, &input, 1.0f / 60.0f);
   }
}

/* The overlay alone, on black. */
static void
save_overlay(const char *folder)
{
   static const vm_overlay_sample before;
   static const vm_overlay_sample now = {
      .time_us = 500000u, .ticks = 14000000u, .pictures = 14, .vertices = 610000u,
      .dropped = 320, .decode_us = 480000u, .phases = { 3, 210, 60, 10, 5, 0, 0, 12, 30, 4, 150, 16 },
      .draws = 2048, .peak_draws = 2368, .draw_limit = 2048,
   };
   const wii_overlay_config all = { .item = { true, true, true, true, true } };
   char text[VM_OVERLAY_LINES][VM_OVERLAY_TEXT];
   const unsigned lines = vm_overlay_text(&all, &before, &now, text);
   char path[1024];
   snprintf(path, sizeof(path), "%s/overlay_854x480.png", folder);
   vm_ttf_begin_frame(&s_ttf);
   vm_canvas_begin(&s_canvas, &s_ttf.font, 854, 480, VM_OVERLAY_WIDTH, VM_OVERLAY_HEIGHT);
   vm_overlay_draw(&s_canvas, WII_OVERLAY_TOP_LEFT, text, lines);
   uint8_t *pixels = render(&s_canvas);
   png_image image;
   memset(&image, 0, sizeof(image));
   image.version = PNG_IMAGE_VERSION;
   image.width = 854;
   image.height = 480;
   image.format = PNG_FORMAT_RGBA;
   const bool ok = png_image_write_to_file(&image, path, 0, pixels, 0, NULL) != 0;
   free(pixels);
   printf("%s %s vertices=%u dropped=%u\n", ok ? "wrote" : "FAILED", path, s_canvas.used,
          s_canvas.dropped);
}

static void
save_all(const char *folder, const char *name)
{
   save(folder, name, 1280, 720);
   save(folder, name, 1920, 1080);
   save(folder, name, 854, 480);
}

int
main(int argc, char **argv)
{
   if (argc != 4) {
      fprintf(stderr, "usage: menu_preview <font> <logo.png> <output folder>\n");
      return 1;
   }
   size_t font_size = 0;
   void *font = load(argv[1], &font_size);
   if (!vm_ttf_init(&s_ttf, font, font_size, s_glyphs, GLYPH_SIDE, GLYPH_SIDE, GLYPH_SIDE)) {
      fprintf(stderr, "cannot use %s\n", argv[1]);
      return 1;
   }
   vm_canvas_init(&s_canvas, s_vertices, MAX_VERTICES);
   size_t logo_size = 0;
   void *logo = load(argv[2], &logo_size);
   static uint8_t pixels[128u * 128u * 4u];
   if (vm_png_fit(logo, logo_size, 128, 128, pixels)) {
      put_image(pixels, 0, 0, 128, 128, s_menu_images.logo_uv);
      s_menu_images.has_logo = true;
   }
   make_icon(&s_items[2], 0, "BUBBLES", 0x3D7BD9u, 0x1C3F8Fu);
   make_icon(&s_items[3], 1, "Cards", 0x3FA35Bu, 0x1B5E33u);
   make_icon(&s_items[5], 2, "RACER", 0x5B3FA8u, 0xD0578Eu);
   make_icon(&s_items[6], 3, "synth", 0xE88B2Eu, 0xB03A2Eu);
   make_icon(&s_items[8], 4, "TILES", 0x444B55u, 0x20242Bu);

   make_picture(&s_items[0], 0, "HARBOR", 0x101B3Au, 0x3D6E9Eu);
   make_picture(&s_items[13], 1, "HARBOR", 0x101B3Au, 0x3D6E9Eu);
   make_picture(&s_items[14], 2, "KITES", 0x4AA3D9u, 0xBFE4F2u);

   const char *folder = argv[3];
   save_overlay(folder);
   menu_init(&s_menu);
   s_menu.version = "nightly-3fa91c2b";
   run(0, 7.0f);
   save_all(folder, "empty");

   menu_set_items(&s_menu, s_items, ITEM_COUNT, s_items[2].location);
   run(MENU_DOWN, 1.0f);
   save_all(folder, "list");
   run(MENU_DOWN, 0.5f);
   run(MENU_DOWN, 0.5f);
   save_all(folder, "list_long_names");
   run(MENU_LEFT, 1.0f);
   save_all(folder, "list_titles");
   run(MENU_ACCEPT, 1.0f);
   save_all(folder, "details_channel");
   run(MENU_CANCEL, 0.5f);
   run(MENU_LEFT, 1.0f);
   save_all(folder, "list_discs");
   run(MENU_LEFT, 1.0f);
   run(MENU_PAGE_DOWN, 1.0f);
   menu_failed(&s_menu, "console_demo.dol: Aroma's RPX loader is not available");
   save_all(folder, "list_end_message");
   menu_set_items(&s_menu, s_items, ITEM_COUNT, s_items[2].location);
   s_menu.message[0] = '\0';
   run(MENU_ACCEPT, 1.0f);
   save_all(folder, "details");
   wii_config general;
   wii_config_defaults(&general);
   wii_config own = general;
   own.draw_limit = 4096u;
   own.overlay.item[WII_OVERLAY_DRAWS] = true;
   menu_settings(&s_menu, &own, &general);
   run(MENU_DOWN, 0.5f);
   save_all(folder, "settings");
   run(MENU_PAGE_DOWN, 0.5f);
   run(MENU_PAGE_DOWN, 0.5f);
   save_all(folder, "settings_scrolled");
   run(MENU_CANCEL, 0.5f);
   run(MENU_CANCEL, 0.5f);
   menu_set_items(&s_menu, s_items, ITEM_COUNT, s_items[5].location);
   run(MENU_ACCEPT, 0.5f);
   run(MENU_RIGHT, 0.5f);
   save_all(folder, "details_long_names");
   menu_starting(&s_menu);
   run(0, 0.3f);
   save_all(folder, "starting");
   menu_set_items(&s_menu, s_items, ITEM_COUNT, s_items[0].location);
   run(MENU_ADD, 0.5f);
   run(MENU_DOWN, 1.0f);
   save_all(folder, "wads");
   run(MENU_ACCEPT, 1.0f);
   save_all(folder, "wads_details");
   menu_installing(&s_menu);
   s_menu.percent = 43;
   run(0, 0.5f);
   save_all(folder, "wads_installing");
   menu_installed(&s_menu, "Kite Season: installed");
   run(0, 1.0f);
   save_all(folder, "wads_installed");
   printf("most vertices: %u\n", s_most_vertices);
   vm_ttf_free(&s_ttf);
   free(font);
   free(logo);
   return 0;
}
