/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdlib.h>
#include <string.h>

#include <png.h>

#include "vm/png.h"

static uint8_t s_out[128u * 48u * 4u];

/* A PNG of one colour; the caller frees it. */
static uint8_t *
make_png(uint32_t width, uint32_t height, uint32_t rgba, size_t *size)
{
   uint8_t *pixels = malloc((size_t) width * height * 4u);
   for (size_t i = 0; pixels && i < (size_t) width * height; i++) {
      pixels[i * 4u] = (uint8_t) (rgba >> 24);
      pixels[i * 4u + 1u] = (uint8_t) (rgba >> 16);
      pixels[i * 4u + 2u] = (uint8_t) (rgba >> 8);
      pixels[i * 4u + 3u] = (uint8_t) rgba;
   }
   png_image image;
   memset(&image, 0, sizeof(image));
   image.version = PNG_IMAGE_VERSION;
   image.width = width;
   image.height = height;
   image.format = PNG_FORMAT_RGBA;
   png_alloc_size_t bytes = 0;
   uint8_t *png = NULL;
   if (png_image_write_to_memory(&image, NULL, &bytes, 0, pixels, 0, NULL)) {
      png = malloc(bytes);
      WII_CHECK(png_image_write_to_memory(&image, png, &bytes, 0, pixels, 0, NULL) != 0);
   }
   free(pixels);
   *size = bytes;
   return png;
}

static uint32_t
pixel(uint32_t x, uint32_t y)
{
   const uint8_t *p = s_out + (y * 128u + x) * 4u;
   return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
}

WII_TEST(png_icon_of_the_usual_size_is_kept)
{
   size_t size = 0;
   uint8_t *png = make_png(128, 48, 0x336699FFu, &size);
   WII_CHECK(vm_png_fit(png, size, 128, 48, s_out));
   WII_CHECK_U32(pixel(0, 0), 0x336699FFu);
   WII_CHECK_U32(pixel(127, 47), 0x336699FFu);
   free(png);
}

WII_TEST(png_of_another_size_is_fitted_and_centred)
{
   size_t size = 0;
   /* 512x512 becomes 48x48 in the middle. */
   uint8_t *png = make_png(512, 512, 0xFF8000FFu, &size);
   WII_CHECK(vm_png_fit(png, size, 128, 48, s_out));
   WII_CHECK_U32(pixel(39, 24), 0);
   WII_CHECK_U32(pixel(40, 0), 0xFF8000FFu);
   WII_CHECK_U32(pixel(87, 47), 0xFF8000FFu);
   WII_CHECK_U32(pixel(88, 24), 0);
   free(png);
   /* A small one is not enlarged. */
   png = make_png(16, 16, 0x00FF00FFu, &size);
   WII_CHECK(vm_png_fit(png, size, 128, 48, s_out));
   WII_CHECK_U32(pixel(55, 24), 0);
   WII_CHECK_U32(pixel(56, 16), 0x00FF00FFu);
   free(png);
   /* A line one pixel high still shows. */
   png = make_png(1024, 1, 0x0000FFFFu, &size);
   WII_CHECK(vm_png_fit(png, size, 128, 48, s_out));
   WII_CHECK_U32(pixel(64, 23), 0x0000FFFFu);
   free(png);
}

WII_TEST(png_too_large_is_refused)
{
   size_t size = 0;
   uint8_t *png = make_png(VM_PNG_MAX_SIDE + 1u, 1, 0xFFFFFFFFu, &size);
   WII_CHECK(!vm_png_fit(png, size, 128, 48, s_out));
   WII_CHECK(!vm_png_fit(png, VM_PNG_MAX_FILE + 1u, 128, 48, s_out));
   free(png);
}

/* Cut short at every length, and with every byte damaged in turn: refused or
 * read, but never a crash. Run under a sanitizer to see more. */
WII_TEST(png_damaged_files_do_no_harm)
{
   size_t size = 0;
   uint8_t *png = make_png(64, 32, 0x12345678u, &size);
   for (size_t length = 0; length < size; length++) {
      uint8_t *cut = malloc(length + 1u); /* its own block, so overruns show */
      memcpy(cut, png, length);
      const bool read = vm_png_fit(cut, length, 128, 48, s_out);
      WII_CHECK(!read || length > size - 13u); /* only the end marker may be missing */
      free(cut);
   }
   for (size_t at = 0; at < size; at++) {
      const uint8_t kept = png[at];
      for (unsigned bit = 0; bit < 8; bit++) {
         png[at] = (uint8_t) (kept ^ 1u << bit);
         (void) vm_png_fit(png, size, 128, 48, s_out);
      }
      png[at] = kept;
   }
   WII_CHECK(!vm_png_fit("not a png", 9, 128, 48, s_out));
   WII_CHECK(!vm_png_fit(NULL, 0, 128, 48, s_out));
   free(png);
}
