/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/font.h"

uint32_t
vm_utf8_next(const char *text, size_t length, size_t *at)
{
   while (*at < length && text[*at] != '\0') {
      const uint8_t lead = (uint8_t) text[*at];
      (*at)++;
      if (lead < 0x80u) {
         return lead;
      }
      unsigned more = 0;
      uint32_t code = 0;
      uint32_t least = 0; /* shorter forms exist below this: not valid */
      if ((lead & 0xE0u) == 0xC0u) {
         more = 1, code = lead & 0x1Fu, least = 0x80u;
      } else if ((lead & 0xF0u) == 0xE0u) {
         more = 2, code = lead & 0x0Fu, least = 0x800u;
      } else if ((lead & 0xF8u) == 0xF0u) {
         more = 3, code = lead & 0x07u, least = 0x10000u;
      } else {
         continue;
      }
      size_t next = *at;
      while (more > 0 && next < length && ((uint8_t) text[next] & 0xC0u) == 0x80u) {
         code = code << 6 | ((uint8_t) text[next] & 0x3Fu);
         next++;
         more--;
      }
      if (more == 0 && code >= least && code <= 0x10FFFFu &&
          (code < 0xD800u || code > 0xDFFFu)) {
         *at = next;
         return code;
      }
   }
   return 0;
}

float
vm_text_width(vm_font *font, vm_text_style style, const char *text, size_t length)
{
   float width = 0.0f;
   size_t at = 0;
   uint32_t code;
   while ((code = vm_utf8_next(text, length, &at)) != 0) {
      if (code >= 0x20u) {
         width += font->advance(font, code) * style.size;
      }
   }
   return width;
}

/* Where text without spaces may break: before most CJK characters. */
static bool
is_ideographic(uint32_t code)
{
   return (code >= 0x3040u && code <= 0x9FFFu) || (code >= 0xAC00u && code <= 0xD7A3u) ||
          (code >= 0xF900u && code <= 0xFAFFu) || (code >= 0x20000u && code <= 0x3FFFFu);
}

uint32_t
vm_text_wrap(vm_font *font, vm_text_style style, const char *text, float width,
             vm_text_line *lines, uint32_t max)
{
   uint32_t count = 0;
   size_t start = 0; /* of the line */
   while (count < max && text[start] != '\0') {
      size_t at = start;
      size_t end = start;       /* of the line's text, without trailing spaces */
      size_t break_end = start; /* the same at the last place it may break */
      size_t break_next = 0;    /* where the next line then starts; 0: nowhere */
      size_t next = 0;
      float used = 0.0f;
      for (;;) {
         const size_t before = at;
         const uint32_t code = vm_utf8_next(text, SIZE_MAX, &at);
         if (code == 0 || code == '\n') {
            next = at;
            break;
         }
         const bool space = code == ' ' || code == '\t' || code == '\r';
         if (is_ideographic(code) && before > start) {
            break_end = end;
            break_next = before;
         }
         used += code >= 0x20u ? font->advance(font, code) * style.size : 0.0f;
         if (!space && used > width && end > start) {
            /* Over the edge: back to the last break, or cut the word. */
            if (break_next == 0) {
               break_end = before;
               break_next = before;
            }
            end = break_end;
            next = break_next;
            break;
         }
         if (space) {
            break_end = end;
            break_next = at;
         } else {
            end = at;
         }
      }
      lines[count].start = (uint32_t) start;
      lines[count].length = (uint32_t) (end - start);
      count++;
      start = next;
   }
   return count;
}
