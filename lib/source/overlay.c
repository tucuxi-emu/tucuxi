/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/overlay.h"

#include <stdio.h>

#define LINE_STEP 27.0f
#define PADDING 12.0f
/* TVs may cut the picture's edges. */
#define MARGIN_X 40.0f
#define MARGIN_Y 28.0f

bool
vm_overlay_wanted(const wii_overlay_config *config)
{
   for (unsigned i = 0; i < WII_OVERLAY_ITEMS; i++) {
      if (config->item[i]) {
         return true;
      }
   }
   return false;
}

/* a / b in tenths, rounded, or 0 for nothing over nothing. */
static uint32_t
tenths(uint64_t a, uint64_t b)
{
   return b > 0u ? (uint32_t) ((a * 10u + b / 2u) / b) : 0u;
}

static uint32_t
rounded(uint64_t a, uint64_t b)
{
   return b > 0u ? (uint32_t) ((a + b / 2u) / b) : 0u;
}

static unsigned
time_text(const vm_overlay_sample *before, const vm_overlay_sample *now, uint32_t elapsed,
          char text[2][VM_OVERLAY_TEXT])
{
   uint32_t spent[WII_PROFILE_PHASES];
   uint32_t all = 0;
   for (unsigned i = 0; i < WII_PROFILE_PHASES; i++) {
      spent[i] = now->phases[i] - before->phases[i];
      all += spent[i];
   }
   const uint32_t helpers = spent[WII_PROFILE_HELPER] + spent[WII_PROFILE_MEMORY] +
                            spent[WII_PROFILE_DISPATCH] + spent[WII_PROFILE_INTERPRET];
   const uint32_t graphics = spent[WII_PROFILE_GX] + spent[WII_PROFILE_PUBLISH];
   const uint32_t devices =
      spent[WII_PROFILE_DEVICES] + spent[WII_PROFILE_COMPILE] + spent[WII_PROFILE_OTHER];
   snprintf(text[0], VM_OVERLAY_TEXT, "Code %u%%, helpers %u%%, graphics %u%%, devices %u%%",
            (unsigned) rounded(100u * (uint64_t) spent[WII_PROFILE_NATIVE], all),
            (unsigned) rounded(100u * (uint64_t) helpers, all),
            (unsigned) rounded(100u * (uint64_t) graphics, all),
            (unsigned) rounded(100u * (uint64_t) devices, all));
   snprintf(text[1], VM_OVERLAY_TEXT, "Waiting %u%%, drawing %u%%; graphics core busy %u%%",
            (unsigned) rounded(100u * (uint64_t) spent[WII_PROFILE_WAIT], all),
            (unsigned) rounded(100u * (uint64_t) spent[WII_PROFILE_DRAW], all),
            (unsigned) rounded(100u * (uint64_t) (now->decode_us - before->decode_us), elapsed));
   return 2;
}

unsigned
vm_overlay_text(const wii_overlay_config *config, const vm_overlay_sample *before,
                const vm_overlay_sample *now, char text[VM_OVERLAY_LINES][VM_OVERLAY_TEXT])
{
   const uint32_t elapsed = now->time_us - before->time_us;
   const uint32_t pictures = now->pictures - before->pictures;
   const uint32_t vertices = now->vertices - before->vertices;
   unsigned lines = 0;
   if (config->item[WII_OVERLAY_FPS]) {
      const uint32_t fps = tenths(1000000u * (uint64_t) pictures, elapsed);
      snprintf(text[lines++], VM_OVERLAY_TEXT, "%u.%u fps", (unsigned) (fps / 10u),
               (unsigned) (fps % 10u));
   }
   if (config->item[WII_OVERLAY_SPEED]) {
      /* 60.75 ticks a microsecond. */
      snprintf(text[lines++], VM_OVERLAY_TEXT, "Speed %u%%",
               (unsigned) rounded(400u * (uint64_t) (now->ticks - before->ticks),
                                  243u * (uint64_t) elapsed));
   }
   if (config->item[WII_OVERLAY_DRAWS]) {
      const uint32_t dropped = now->dropped - before->dropped;
      char over[32] = "";
      if (dropped > 0) {
         snprintf(over, sizeof(over), ", %u DROPPED", (unsigned) dropped);
      }
      snprintf(text[lines++], VM_OVERLAY_TEXT, "Draws %u of %u, most %u%s",
               (unsigned) now->draws, (unsigned) now->draw_limit, (unsigned) now->peak_draws,
               over);
   }
   if (config->item[WII_OVERLAY_VERTICES]) {
      const uint32_t rate = tenths(1000u * (uint64_t) vertices, elapsed);
      char each[32] = "";
      if (pictures > 0) {
         snprintf(each, sizeof(each), "%u a picture, ", (unsigned) rounded(vertices, pictures));
      }
      snprintf(text[lines++], VM_OVERLAY_TEXT, "Vertices %s%u.%u thousand/s", each,
               (unsigned) (rate / 10u), (unsigned) (rate % 10u));
   }
   if (config->item[WII_OVERLAY_TIME]) {
      lines += time_text(before, now, elapsed, &text[lines]);
   }
   return lines;
}

void
vm_overlay_draw(vm_canvas *canvas, wii_overlay_corner corner,
                const char text[VM_OVERLAY_LINES][VM_OVERLAY_TEXT], unsigned lines)
{
   static const vm_text_style style = { 21.0f, true };
   if (lines == 0) {
      return;
   }
   float width = 0.0f;
   for (unsigned i = 0; i < lines; i++) {
      const float line = vm_text_width(canvas->font, style, text[i], SIZE_MAX);
      width = line > width ? line : width;
   }
   const bool right = corner == WII_OVERLAY_TOP_RIGHT || corner == WII_OVERLAY_BOTTOM_RIGHT;
   const bool low = corner == WII_OVERLAY_BOTTOM_LEFT || corner == WII_OVERLAY_BOTTOM_RIGHT;
   vm_area box = { MARGIN_X, MARGIN_Y, width + 2.0f * PADDING,
                   (float) lines * LINE_STEP + PADDING };
   if (right) {
      box.x = VM_OVERLAY_WIDTH - MARGIN_X - box.width;
   }
   if (low) {
      box.y = VM_OVERLAY_HEIGHT - MARGIN_Y - box.height;
   }
   const vm_color dark = vm_color_hex(0x000000u, 0.6f);
   vm_canvas_rect(canvas, &box, dark, dark, dark, dark);
   for (unsigned i = 0; i < lines; i++) {
      vm_canvas_text(canvas, box.x + PADDING,
                     box.y + 0.5f * PADDING + (float) i * LINE_STEP + 20.0f, style, VM_TEXT_LEFT,
                     vm_color_hex(0xFFFFFFu, 1.0f), text[i], SIZE_MAX);
   }
}
