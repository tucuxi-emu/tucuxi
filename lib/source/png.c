/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/png.h"

#include <stdlib.h>
#include <string.h>

#include <png.h>

/* Average the source pixels under one target pixel, weighted by how much of
 * each is covered and by its alpha, so clear pixels add no colour. */
static void
average(const uint8_t *source, uint32_t stride, const float box[4], uint32_t width,
        uint32_t height, uint8_t *out)
{
   float sum[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
   float area = 0.0f;
   for (uint32_t y = (uint32_t) box[1]; y < height && (float) y < box[3]; y++) {
      const float y0 = (float) y > box[1] ? (float) y : box[1];
      const float y1 = (float) (y + 1u) < box[3] ? (float) (y + 1u) : box[3];
      for (uint32_t x = (uint32_t) box[0]; x < width && (float) x < box[2]; x++) {
         const float x0 = (float) x > box[0] ? (float) x : box[0];
         const float x1 = (float) (x + 1u) < box[2] ? (float) (x + 1u) : box[2];
         const float weight = (x1 - x0) * (y1 - y0);
         const uint8_t *pixel = source + ((size_t) y * stride + x) * 4u;
         const float alpha = weight * (float) pixel[3];
         sum[0] += alpha * (float) pixel[0];
         sum[1] += alpha * (float) pixel[1];
         sum[2] += alpha * (float) pixel[2];
         sum[3] += alpha;
         area += weight;
      }
   }
   for (unsigned c = 0; c < 3; c++) {
      out[c] = sum[3] > 0.0f ? (uint8_t) (sum[c] / sum[3] + 0.5f) : 0;
   }
   out[3] = area > 0.0f ? (uint8_t) (sum[3] / area + 0.5f) : 0;
}

static void
fit(const uint8_t *source, uint32_t source_width, uint32_t source_height, uint32_t width,
    uint32_t height, uint8_t *rgba)
{
   const float by_width = (float) source_width / (float) width;
   const float by_height = (float) source_height / (float) height;
   float ratio = by_width > by_height ? by_width : by_height;
   ratio = ratio > 1.0f ? ratio : 1.0f;
   uint32_t shown_width = (uint32_t) ((float) source_width / ratio + 0.5f);
   uint32_t shown_height = (uint32_t) ((float) source_height / ratio + 0.5f);
   shown_width = shown_width < 1u ? 1u : shown_width > width ? width : shown_width;
   shown_height = shown_height < 1u ? 1u : shown_height > height ? height : shown_height;
   const uint32_t left = (width - shown_width) / 2u;
   const uint32_t top = (height - shown_height) / 2u;
   const float step_x = (float) source_width / (float) shown_width;
   const float step_y = (float) source_height / (float) shown_height;

   memset(rgba, 0, (size_t) width * height * 4u);
   for (uint32_t y = 0; y < shown_height; y++) {
      for (uint32_t x = 0; x < shown_width; x++) {
         const float box[4] = { (float) x * step_x, (float) y * step_y,
                                (float) (x + 1u) * step_x, (float) (y + 1u) * step_y };
         average(source, source_width, box, source_width, source_height,
                 rgba + ((size_t) (top + y) * width + left + x) * 4u);
      }
   }
}

bool
vm_png_fit(const void *data, size_t size, uint32_t width, uint32_t height, uint8_t *rgba)
{
   if (!data || size == 0 || size > VM_PNG_MAX_FILE || width == 0 || height == 0 || !rgba) {
      return false;
   }
   png_image image;
   memset(&image, 0, sizeof(image));
   image.version = PNG_IMAGE_VERSION;
   if (!png_image_begin_read_from_memory(&image, data, size)) {
      return false;
   }
   if (image.width == 0 || image.height == 0 || image.width > VM_PNG_MAX_SIDE ||
       image.height > VM_PNG_MAX_SIDE) {
      png_image_free(&image);
      return false;
   }
   image.format = PNG_FORMAT_RGBA;
   uint8_t *pixels = malloc(PNG_IMAGE_SIZE(image));
   if (!pixels) {
      png_image_free(&image);
      return false;
   }
   /* Frees what it holds whether or not it succeeds. */
   const bool read = png_image_finish_read(&image, NULL, pixels, 0, NULL) != 0;
   if (read) {
      fit(pixels, image.width, image.height, width, height, rgba);
   }
   free(pixels);
   return read;
}
