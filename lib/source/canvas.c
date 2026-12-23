/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/canvas.h"

#include <math.h>
#include <string.h>

/* Points on a full circle in the table; divisible by every step below. */
#define CIRCLE_POINTS 48u
/* Outline points of a rounded rectangle: four quarter circles. */
#define OUTLINE_MAX (CIRCLE_POINTS + 4u)

/* cos(i * 7.5 degrees), a quarter circle; the rest follows by symmetry. */
static const float s_quarter[CIRCLE_POINTS / 4u + 1u] = {
   1.0f,        0.99144486f, 0.96592583f, 0.92387953f, 0.86602540f, 0.79335334f, 0.70710678f,
   0.60876143f, 0.5f,        0.38268343f, 0.25881905f, 0.13052619f, 0.0f,
};

static float
circle_cos(uint32_t point)
{
   const uint32_t quarter = CIRCLE_POINTS / 4u;
   point %= CIRCLE_POINTS;
   if (point <= quarter) {
      return s_quarter[point];
   }
   if (point <= 2u * quarter) {
      return -s_quarter[2u * quarter - point];
   }
   if (point <= 3u * quarter) {
      return -s_quarter[point - 2u * quarter];
   }
   return s_quarter[4u * quarter - point];
}

static float
circle_sin(uint32_t point)
{
   return circle_cos(point + 3u * CIRCLE_POINTS / 4u);
}

/* How many table points to step so that a circle of this radius looks
 * round without wasting vertices on small ones. */
static uint32_t
circle_step(float radius_pixels)
{
   if (radius_pixels < 5.0f) {
      return 6u;
   }
   if (radius_pixels < 12.0f) {
      return 4u;
   }
   if (radius_pixels < 20.0f) {
      return 3u;
   }
   return radius_pixels < 80.0f ? 2u : 1u;
}

vm_color
vm_color_hex(uint32_t rgb, float alpha)
{
   const vm_color color = { (float) (rgb >> 16 & 0xFFu) / 255.0f,
                            (float) (rgb >> 8 & 0xFFu) / 255.0f, (float) (rgb & 0xFFu) / 255.0f,
                            alpha };
   return color;
}

vm_color
vm_color_mix(vm_color a, vm_color b, float t)
{
   const vm_color color = { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t,
                            a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t };
   return color;
}

void
vm_canvas_init(vm_canvas *canvas, vm_canvas_vertex *vertices, uint32_t capacity)
{
   memset(canvas, 0, sizeof(*canvas));
   canvas->vertices = vertices;
   canvas->capacity = capacity;
}

void
vm_canvas_begin(vm_canvas *canvas, vm_font *font, uint32_t width, uint32_t height,
                float unit_width, float unit_height)
{
   canvas->used = 0;
   canvas->dropped = 0;
   canvas->batch_count = 0;
   canvas->font = font;
   canvas->width = width;
   canvas->height = height;
   canvas->scale_x = (float) width / unit_width;
   canvas->scale_y = (float) height / unit_height;
   canvas->alpha = 1.0f;
   vm_canvas_clip(canvas, NULL);
}

static uint32_t
clamp_pixel(float value, uint32_t max)
{
   if (!(value > 0.0f)) {
      return 0;
   }
   return value >= (float) max ? max : (uint32_t) value;
}

void
vm_canvas_clip(vm_canvas *canvas, const vm_area *area)
{
   if (!area) {
      canvas->clip[0] = 0;
      canvas->clip[1] = 0;
      canvas->clip[2] = canvas->width;
      canvas->clip[3] = canvas->height;
      return;
   }
   const uint32_t left = clamp_pixel(floorf(area->x * canvas->scale_x), canvas->width);
   const uint32_t top = clamp_pixel(floorf(area->y * canvas->scale_y), canvas->height);
   const uint32_t right =
      clamp_pixel(ceilf((area->x + area->width) * canvas->scale_x), canvas->width);
   const uint32_t bottom =
      clamp_pixel(ceilf((area->y + area->height) * canvas->scale_y), canvas->height);
   canvas->clip[0] = left;
   canvas->clip[1] = top;
   canvas->clip[2] = right > left ? right - left : 0;
   canvas->clip[3] = bottom > top ? bottom - top : 0;
}

/* Room for `count` vertices sampling `source`, or NULL when there is none
 * or nothing of them could be seen. */
static vm_canvas_vertex *
take(vm_canvas *canvas, vm_canvas_source source, uint32_t count)
{
   if (canvas->clip[2] == 0 || canvas->clip[3] == 0) {
      return NULL;
   }
   vm_canvas_batch *batch =
      canvas->batch_count > 0 ? &canvas->batches[canvas->batch_count - 1u] : NULL;
   const bool same = batch && batch->source == source && batch->clip_x == canvas->clip[0] &&
                     batch->clip_y == canvas->clip[1] && batch->clip_width == canvas->clip[2] &&
                     batch->clip_height == canvas->clip[3];
   if (count > canvas->capacity - canvas->used ||
       (!same && canvas->batch_count == VM_CANVAS_MAX_BATCHES)) {
      canvas->dropped += count;
      return NULL;
   }
   if (!same) {
      batch = &canvas->batches[canvas->batch_count++];
      batch->source = source;
      batch->clip_x = canvas->clip[0];
      batch->clip_y = canvas->clip[1];
      batch->clip_width = canvas->clip[2];
      batch->clip_height = canvas->clip[3];
      batch->first = canvas->used;
      batch->count = 0;
   }
   vm_canvas_vertex *vertices = canvas->vertices + canvas->used;
   canvas->used += count;
   batch->count += count;
   return vertices;
}

/* A point of a plain shape, in pixels. */
static vm_canvas_vertex
plain(const vm_canvas *canvas, float x, float y, vm_color color)
{
   color.a *= canvas->alpha;
   const vm_canvas_vertex vertex = { x, y, canvas->font->white_u, canvas->font->white_v, color };
   return vertex;
}

/* Two triangles for corners a, b, c, d in order around the shape. */
static void
put_quad(vm_canvas_vertex *out, const vm_canvas_vertex *a, const vm_canvas_vertex *b,
         const vm_canvas_vertex *c, const vm_canvas_vertex *d)
{
   out[0] = *a;
   out[1] = *b;
   out[2] = *c;
   out[3] = *a;
   out[4] = *c;
   out[5] = *d;
}

void
vm_canvas_quad(vm_canvas *canvas, const float points[8], const vm_color colors[4])
{
   vm_canvas_vertex *out = take(canvas, VM_CANVAS_GLYPHS, 6);
   if (!out) {
      return;
   }
   vm_canvas_vertex corners[4];
   for (unsigned i = 0; i < 4; i++) {
      corners[i] = plain(canvas, points[2u * i] * canvas->scale_x,
                         points[2u * i + 1u] * canvas->scale_y, colors[i]);
   }
   put_quad(out, &corners[0], &corners[1], &corners[2], &corners[3]);
}

void
vm_canvas_rect(vm_canvas *canvas, const vm_area *area, vm_color top_left, vm_color top_right,
               vm_color bottom_left, vm_color bottom_right)
{
   const float right = area->x + area->width;
   const float bottom = area->y + area->height;
   const float points[8] = { area->x, area->y, right, area->y, right, bottom, area->x, bottom };
   const vm_color colors[4] = { top_left, top_right, bottom_right, bottom_left };
   vm_canvas_quad(canvas, points, colors);
}

/* A rounded rectangle in pixels. */
typedef struct outline
{
   float left;
   float top;
   float right;
   float bottom;
   float radius;
   uint32_t step;
} outline;

static outline
outline_of(const vm_canvas *canvas, const vm_area *area, float radius)
{
   outline shape;
   shape.left = area->x * canvas->scale_x;
   shape.top = area->y * canvas->scale_y;
   shape.right = (area->x + area->width) * canvas->scale_x;
   shape.bottom = (area->y + area->height) * canvas->scale_y;
   const float width = shape.right - shape.left;
   const float height = shape.bottom - shape.top;
   const float most = (width < height ? width : height) * 0.5f;
   shape.radius = radius * canvas->scale_y;
   if (shape.radius > most) {
      shape.radius = most;
   }
   shape.step = circle_step(shape.radius);
   return shape;
}

/* The shape's outline moved outwards by `grow` pixels, clockwise from the
 * right end of its bottom right corner. */
static uint32_t
outline_points(const outline *shape, float grow, float (*points)[2])
{
   const float radius = shape->radius + grow > 0.0f ? shape->radius + grow : 0.0f;
   const float inset = shape->radius - (radius - grow); /* a corner cut square */
   uint32_t count = 0;
   for (uint32_t corner = 0; corner < 4u; corner++) {
      const bool right = corner == 0 || corner == 3u;
      const bool bottom = corner < 2u;
      const float x = right ? shape->right - shape->radius + inset
                            : shape->left + shape->radius - inset;
      const float y = bottom ? shape->bottom - shape->radius + inset
                             : shape->top + shape->radius - inset;
      const uint32_t first = corner * CIRCLE_POINTS / 4u;
      for (uint32_t i = 0; i <= CIRCLE_POINTS / 4u; i += shape->step) {
         points[count][0] = x + circle_cos(first + i) * radius;
         points[count][1] = y + circle_sin(first + i) * radius;
         count++;
      }
   }
   return count;
}

/* The band between two outlines with the same number of points. */
static void
put_band(vm_canvas *canvas, float (*inner)[2], float (*outer)[2], uint32_t count,
         const vm_color *inner_colors, const vm_color *outer_colors)
{
   vm_canvas_vertex *out = take(canvas, VM_CANVAS_GLYPHS, count * 6u);
   if (!out) {
      return;
   }
   for (uint32_t i = 0; i < count; i++) {
      const uint32_t j = i + 1u < count ? i + 1u : 0;
      const vm_canvas_vertex a = plain(canvas, inner[i][0], inner[i][1], inner_colors[i]);
      const vm_canvas_vertex b = plain(canvas, outer[i][0], outer[i][1], outer_colors[i]);
      const vm_canvas_vertex c = plain(canvas, outer[j][0], outer[j][1], outer_colors[j]);
      const vm_canvas_vertex d = plain(canvas, inner[j][0], inner[j][1], inner_colors[j]);
      put_quad(out + i * 6u, &a, &b, &c, &d);
   }
}

void
vm_canvas_round_rect(vm_canvas *canvas, const vm_area *area, float radius, float soften,
                     vm_color top, vm_color bottom)
{
   if (area->width <= 0.0f || area->height <= 0.0f) {
      return;
   }
   const outline shape = outline_of(canvas, area, radius);
   float half = soften * canvas->scale_y * 0.5f;
   half = half > 0.5f ? half : 0.5f;
   float inner[OUTLINE_MAX][2];
   float outer[OUTLINE_MAX][2];
   vm_color inner_colors[OUTLINE_MAX];
   vm_color outer_colors[OUTLINE_MAX];
   const uint32_t count = outline_points(&shape, -half, inner);
   outline_points(&shape, half, outer);

   const float height = shape.bottom - shape.top;
   for (uint32_t i = 0; i < count; i++) {
      float t = (inner[i][1] - shape.top) / height;
      t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
      inner_colors[i] = vm_color_mix(top, bottom, t);
      outer_colors[i] = inner_colors[i];
      outer_colors[i].a = 0.0f;
   }

   vm_canvas_vertex *out = take(canvas, VM_CANVAS_GLYPHS, count * 3u);
   if (!out) {
      return;
   }
   const vm_canvas_vertex center =
      plain(canvas, (shape.left + shape.right) * 0.5f, (shape.top + shape.bottom) * 0.5f,
            vm_color_mix(top, bottom, 0.5f));
   for (uint32_t i = 0; i < count; i++) {
      const uint32_t j = i + 1u < count ? i + 1u : 0;
      out[i * 3u] = center;
      out[i * 3u + 1u] = plain(canvas, inner[i][0], inner[i][1], inner_colors[i]);
      out[i * 3u + 2u] = plain(canvas, inner[j][0], inner[j][1], inner_colors[j]);
   }
   put_band(canvas, inner, outer, count, inner_colors, outer_colors);
}

void
vm_canvas_round_frame(vm_canvas *canvas, const vm_area *area, float radius, float thickness,
                      vm_color color)
{
   if (area->width <= 0.0f || area->height <= 0.0f) {
      return;
   }
   const outline shape = outline_of(canvas, area, radius);
   float depth = thickness * canvas->scale_y;
   depth = depth > 1.0f ? depth : 1.0f;
   /* From outside in: fading in, solid, fading out. */
   const float grow[4] = { 0.5f, -0.5f, 0.5f - depth, -0.5f - depth };
   float points[4][OUTLINE_MAX][2];
   vm_color colors[4][OUTLINE_MAX];
   uint32_t count = 0;
   for (unsigned ring = 0; ring < 4; ring++) {
      count = outline_points(&shape, grow[ring], points[ring]);
      vm_color faded = color;
      faded.a = ring == 0 || ring == 3u ? 0.0f : color.a;
      for (uint32_t i = 0; i < count; i++) {
         colors[ring][i] = faded;
      }
   }
   for (unsigned band = 0; band < 3; band++) {
      put_band(canvas, points[band + 1u], points[band], count, colors[band + 1u],
               colors[band]);
   }
}

void
vm_canvas_disc(vm_canvas *canvas, float x, float y, float radius, vm_color center,
               vm_color edge)
{
   if (radius <= 0.0f) {
      return;
   }
   const float cx = x * canvas->scale_x;
   const float cy = y * canvas->scale_y;
   const float inner = radius * canvas->scale_y - 0.5f;
   const float outer = inner + 1.0f;
   const uint32_t step = circle_step(outer);
   const uint32_t count = CIRCLE_POINTS / step;
   vm_canvas_vertex *out = take(canvas, VM_CANVAS_GLYPHS, count * 9u);
   if (!out) {
      return;
   }
   vm_color gone = edge;
   gone.a = 0.0f;
   const vm_canvas_vertex middle = plain(canvas, cx, cy, center);
   const float in = inner > 0.0f ? inner : 0.0f;
   for (uint32_t i = 0; i < count; i++) {
      const float c0 = circle_cos(i * step);
      const float s0 = circle_sin(i * step);
      const float c1 = circle_cos((i + 1u) * step);
      const float s1 = circle_sin((i + 1u) * step);
      const vm_canvas_vertex a = plain(canvas, cx + c0 * in, cy + s0 * in, edge);
      const vm_canvas_vertex b = plain(canvas, cx + c0 * outer, cy + s0 * outer, gone);
      const vm_canvas_vertex c = plain(canvas, cx + c1 * outer, cy + s1 * outer, gone);
      const vm_canvas_vertex d = plain(canvas, cx + c1 * in, cy + s1 * in, edge);
      out[i * 9u] = middle;
      out[i * 9u + 1u] = a;
      out[i * 9u + 2u] = d;
      put_quad(out + i * 9u + 3u, &a, &b, &c, &d);
   }
}

void
vm_canvas_ring(vm_canvas *canvas, float x, float y, float radius, float thickness,
               vm_color color)
{
   if (radius <= 0.0f) {
      return;
   }
   /* Brightest in the middle of the line and fading to both sides: two bands
    * instead of vm_canvas_round_frame()'s three, and no corners to repeat. */
   const float cx = x * canvas->scale_x;
   const float cy = y * canvas->scale_y;
   const float outer = radius * canvas->scale_y + 0.5f;
   float middle = outer - 0.5f - thickness * canvas->scale_y * 0.5f;
   middle = middle > 0.0f ? middle : 0.0f;
   const float inner = 2.0f * middle - outer > 0.0f ? 2.0f * middle - outer : 0.0f;
   const uint32_t step = circle_step(outer);
   const uint32_t count = CIRCLE_POINTS / step;
   vm_canvas_vertex *out = take(canvas, VM_CANVAS_GLYPHS, count * 12u);
   if (!out) {
      return;
   }
   vm_color gone = color;
   gone.a = 0.0f;
   for (uint32_t i = 0; i < count; i++) {
      const float c0 = circle_cos(i * step);
      const float s0 = circle_sin(i * step);
      const float c1 = circle_cos((i + 1u) * step);
      const float s1 = circle_sin((i + 1u) * step);
      const vm_canvas_vertex a0 = plain(canvas, cx + c0 * inner, cy + s0 * inner, gone);
      const vm_canvas_vertex b0 = plain(canvas, cx + c0 * middle, cy + s0 * middle, color);
      const vm_canvas_vertex d0 = plain(canvas, cx + c0 * outer, cy + s0 * outer, gone);
      const vm_canvas_vertex a1 = plain(canvas, cx + c1 * inner, cy + s1 * inner, gone);
      const vm_canvas_vertex b1 = plain(canvas, cx + c1 * middle, cy + s1 * middle, color);
      const vm_canvas_vertex d1 = plain(canvas, cx + c1 * outer, cy + s1 * outer, gone);
      put_quad(out + i * 12u, &a0, &b0, &b1, &a1);
      put_quad(out + i * 12u + 6u, &b0, &d0, &d1, &b1);
   }
}

void
vm_canvas_image(vm_canvas *canvas, const vm_area *area, const float uv[4], vm_color tint)
{
   vm_canvas_vertex *out = take(canvas, VM_CANVAS_IMAGES, 6);
   if (!out) {
      return;
   }
   tint.a *= canvas->alpha;
   const float left = area->x * canvas->scale_x;
   const float top = area->y * canvas->scale_y;
   const float right = (area->x + area->width) * canvas->scale_x;
   const float bottom = (area->y + area->height) * canvas->scale_y;
   const vm_canvas_vertex a = { left, top, uv[0], uv[1], tint };
   const vm_canvas_vertex b = { right, top, uv[2], uv[1], tint };
   const vm_canvas_vertex c = { right, bottom, uv[2], uv[3], tint };
   const vm_canvas_vertex d = { left, bottom, uv[0], uv[3], tint };
   put_quad(out, &a, &b, &c, &d);
}

void
vm_canvas_text(vm_canvas *canvas, float x, float baseline, vm_text_style style,
               vm_text_align align, vm_color color, const char *text, size_t length)
{
   vm_font *font = canvas->font;
   if (align != VM_TEXT_LEFT) {
      const float width = vm_text_width(font, style, text, length);
      x -= align == VM_TEXT_CENTER ? width * 0.5f : width;
   }
   color.a *= canvas->alpha;
   const uint32_t pixels = (uint32_t) (style.size * canvas->scale_y + 0.5f);
   const float base = floorf(baseline * canvas->scale_y + 0.5f);
   size_t at = 0;
   uint32_t code;
   while ((code = vm_utf8_next(text, length, &at)) != 0) {
      if (code < 0x20u) {
         continue;
      }
      vm_glyph glyph;
      if (font->glyph(font, code, pixels, style.bold, &glyph) && glyph.width > 0.0f) {
         vm_canvas_vertex *out = take(canvas, VM_CANVAS_GLYPHS, 6);
         if (!out) {
            return;
         }
         /* Whole pixels: the glyph image is then shown as it was drawn. */
         const float left = floorf(x * canvas->scale_x + 0.5f) + glyph.left;
         const float top = base - glyph.top;
         const float right = left + glyph.width;
         const float bottom = top + glyph.height;
         const vm_canvas_vertex a = { left, top, glyph.uv[0], glyph.uv[1], color };
         const vm_canvas_vertex b = { right, top, glyph.uv[2], glyph.uv[1], color };
         const vm_canvas_vertex c = { right, bottom, glyph.uv[2], glyph.uv[3], color };
         const vm_canvas_vertex d = { left, bottom, glyph.uv[0], glyph.uv[3], color };
         put_quad(out, &a, &b, &c, &d);
      }
      x += font->advance(font, code) * style.size;
   }
}

float
vm_canvas_text_fit(vm_canvas *canvas, float x, float baseline, vm_text_style style,
                   vm_text_align align, vm_color color, const char *text, float max_width)
{
   static const char dots[] = "...";
   vm_font *font = canvas->font;
   const float dots_width = vm_text_width(font, style, dots, sizeof(dots));
   float width = 0.0f;
   float kept_width = 0.0f; /* what still leaves room for the dots */
   size_t kept = 0;
   size_t at = 0;
   uint32_t code;
   while (width <= max_width && (code = vm_utf8_next(text, SIZE_MAX, &at)) != 0) {
      width += code >= 0x20u ? font->advance(font, code) * style.size : 0.0f;
      if (code != ' ' && width + dots_width <= max_width) {
         kept = at;
         kept_width = width;
      }
   }
   if (width <= max_width) {
      vm_canvas_text(canvas, x, baseline, style, align, color, text, SIZE_MAX);
      return width;
   }
   const float total = kept_width + dots_width;
   if (align != VM_TEXT_LEFT) {
      x -= align == VM_TEXT_CENTER ? total * 0.5f : total;
   }
   vm_canvas_text(canvas, x, baseline, style, VM_TEXT_LEFT, color, text, kept);
   vm_canvas_text(canvas, x + kept_width, baseline, style, VM_TEXT_LEFT, color, dots,
                  sizeof(dots));
   return total;
}
