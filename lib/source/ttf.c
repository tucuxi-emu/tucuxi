/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/ttf.h"

#include <string.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_ADVANCES_H
#include FT_OUTLINE_H

/* Side of the block of full coverage in the texture's corner. */
#define WHITE_SIDE 4u
/* Largest glyph drawn; a menu's texts are far smaller. */
#define PIXELS_MAX 200u

static void
clear_texture(vm_ttf *ttf)
{
   for (uint32_t y = 0; y < ttf->height; y++) {
      memset(ttf->texels + y * ttf->pitch, y < WHITE_SIDE ? 0xFF : 0, WHITE_SIDE);
      memset(ttf->texels + y * ttf->pitch + WHITE_SIDE, 0, ttf->width - WHITE_SIDE);
   }
   memset(ttf->glyphs, 0, sizeof(ttf->glyphs));
   ttf->glyph_count = 0;
   ttf->row_x = WHITE_SIDE + 1u;
   ttf->row_y = 0;
   ttf->row_height = WHITE_SIDE + 1u;
   ttf->full = false;
   ttf->changed = true;
}

static uint32_t
hash(uint32_t code, uint32_t pixels, bool bold)
{
   uint32_t value = code * 2654435761u ^ (pixels * 2u + (bold ? 1u : 0u)) * 40503u;
   return value ^ value >> 15;
}

static float
ttf_advance(vm_font *font, uint32_t code)
{
   vm_ttf *ttf = (vm_ttf *) font;
   const uint32_t slot = code % VM_TTF_ADVANCES;
   if (ttf->advances[slot].code == code) {
      return ttf->advances[slot].advance;
   }
   FT_Face face = ttf->face;
   FT_Fixed units = 0;
   float advance = 0.0f;
   if (FT_Get_Advance(face, FT_Get_Char_Index(face, code), FT_LOAD_NO_SCALE, &units) == 0) {
      advance = (float) units / (float) face->units_per_EM;
   }
   ttf->advances[slot].code = code;
   ttf->advances[slot].advance = advance;
   return advance;
}

/* Find room for a glyph, left to right in rows. */
static bool
place(vm_ttf *ttf, uint32_t width, uint32_t height, uint32_t *x, uint32_t *y)
{
   if (ttf->row_x + width > ttf->width) {
      ttf->row_x = 0;
      ttf->row_y += ttf->row_height;
      ttf->row_height = 0;
   }
   if (width > ttf->width || ttf->row_y + height > ttf->height) {
      return false;
   }
   *x = ttf->row_x;
   *y = ttf->row_y;
   ttf->row_x += width + 1u; /* a clear texel between neighbours */
   if (height + 1u > ttf->row_height) {
      ttf->row_height = height + 1u;
   }
   return true;
}

/* Draw a character into the texture; false when the font has no picture for
 * it or there is no room (`full` is then set). */
static bool
draw_glyph(vm_ttf *ttf, uint32_t code, uint32_t pixels, bool bold, vm_glyph *glyph)
{
   FT_Face face = ttf->face;
   memset(glyph, 0, sizeof(*glyph));
   if (FT_Set_Pixel_Sizes(face, 0, pixels) != 0 ||
       FT_Load_Char(face, code, FT_LOAD_TARGET_LIGHT | FT_LOAD_NO_BITMAP) != 0) {
      return false;
   }
   FT_GlyphSlot slot = face->glyph;
   if (bold && slot->format == FT_GLYPH_FORMAT_OUTLINE) {
      FT_Outline_Embolden(&slot->outline, (FT_Pos) (pixels * 64u / 24u));
   }
   if (FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL) != 0 ||
       slot->bitmap.pixel_mode != FT_PIXEL_MODE_GRAY) {
      return false;
   }
   const FT_Bitmap *bitmap = &slot->bitmap;
   if (bitmap->width == 0 || bitmap->rows == 0) {
      return true;
   }
   uint32_t x = 0;
   uint32_t y = 0;
   if (!place(ttf, bitmap->width, bitmap->rows, &x, &y)) {
      ttf->full = true;
      return false;
   }
   for (uint32_t row = 0; row < bitmap->rows; row++) {
      memcpy(ttf->texels + (y + row) * ttf->pitch + x,
             bitmap->buffer + (ptrdiff_t) row * bitmap->pitch, bitmap->width);
   }
   ttf->changed = true;
   glyph->uv[0] = (float) x / (float) ttf->width;
   glyph->uv[1] = (float) y / (float) ttf->height;
   glyph->uv[2] = (float) (x + bitmap->width) / (float) ttf->width;
   glyph->uv[3] = (float) (y + bitmap->rows) / (float) ttf->height;
   glyph->left = (float) slot->bitmap_left;
   glyph->top = (float) slot->bitmap_top;
   glyph->width = (float) bitmap->width;
   glyph->height = (float) bitmap->rows;
   return true;
}

static bool
ttf_glyph(vm_font *font, uint32_t code, uint32_t pixels, bool bold, vm_glyph *glyph)
{
   vm_ttf *ttf = (vm_ttf *) font;
   if (pixels == 0 || pixels > PIXELS_MAX) {
      return false;
   }
   uint32_t at = hash(code, pixels, bold) % VM_TTF_GLYPHS;
   while (ttf->glyphs[at].pixels != 0) {
      const vm_ttf_glyph *entry = &ttf->glyphs[at];
      if (entry->code == code && entry->pixels == pixels && entry->bold == bold) {
         *glyph = entry->glyph;
         return entry->drawn;
      }
      at = (at + 1u) % VM_TTF_GLYPHS;
   }
   /* A quarter stays free, so the search above always ends. */
   if (ttf->full || ttf->glyph_count >= VM_TTF_GLYPHS / 4u * 3u) {
      ttf->full = true;
      return false;
   }
   const bool drawn = draw_glyph(ttf, code, pixels, bold, glyph);
   if (ttf->full) {
      return false; /* asked for again once the texture is empty */
   }
   vm_ttf_glyph *entry = &ttf->glyphs[at];
   entry->code = code;
   entry->pixels = (uint16_t) pixels;
   entry->bold = bold;
   entry->drawn = drawn;
   entry->glyph = *glyph;
   ttf->glyph_count++;
   return drawn;
}

bool
vm_ttf_init(vm_ttf *ttf, const void *data, size_t size, uint8_t *texels, uint32_t width,
            uint32_t height, uint32_t pitch)
{
   memset(ttf, 0, sizeof(*ttf));
   if (!data || size == 0 || !texels || width <= WHITE_SIDE || height <= WHITE_SIDE ||
       pitch < width) {
      return false;
   }
   FT_Library library = NULL;
   if (FT_Init_FreeType(&library) != 0) {
      return false;
   }
   FT_Face face = NULL;
   if (FT_New_Memory_Face(library, data, (FT_Long) size, 0, &face) != 0) {
      FT_Done_FreeType(library);
      return false;
   }
   if (!FT_IS_SCALABLE(face) || face->units_per_EM == 0) {
      FT_Done_Face(face);
      FT_Done_FreeType(library);
      return false;
   }
   ttf->library = library;
   ttf->face = face;
   ttf->texels = texels;
   ttf->width = width;
   ttf->height = height;
   ttf->pitch = pitch;
   ttf->font.advance = ttf_advance;
   ttf->font.glyph = ttf_glyph;
   ttf->font.white_u = (float) WHITE_SIDE * 0.5f / (float) width;
   ttf->font.white_v = (float) WHITE_SIDE * 0.5f / (float) height;
   clear_texture(ttf);
   return true;
}

void
vm_ttf_begin_frame(vm_ttf *ttf)
{
   if (ttf->full) {
      clear_texture(ttf);
   }
}

void
vm_ttf_free(vm_ttf *ttf)
{
   if (ttf->face) {
      FT_Done_Face(ttf->face);
      FT_Done_FreeType(ttf->library);
   }
   memset(ttf, 0, sizeof(*ttf));
}
