/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "gx/screen.h"

#include <stddef.h>

#define PICTURE_ASPECT (4.0f / 3.0f)

static float
whole(float value)
{
   return (float) (uint32_t) (value + 0.5f);
}

bool
gx_screen_place(uint32_t width, uint32_t height, float aspect, const gx_screen_rect *shown,
                gx_screen_view *view)
{
   const gx_screen_rect usual = { 0.0f, 0.0f, 640.0f, 480.0f };
   if (width == 0 || height == 0 || !(aspect > 0.0f) || !view) {
      return false;
   }
   if (!shown || shown->width <= 0.0f || shown->height <= 0.0f) {
      shown = &usual;
   }

   gx_screen_rect *picture = &view->picture;
   picture->width = (float) width;
   picture->height = (float) height;
   if (aspect > PICTURE_ASPECT) {
      picture->width = whole((float) width * PICTURE_ASPECT / aspect);
   } else {
      picture->height = whole((float) height * aspect / PICTURE_ASPECT);
   }
   picture->x = (float) (uint32_t) (((float) width - picture->width) * 0.5f);
   picture->y = (float) (uint32_t) (((float) height - picture->height) * 0.5f);

   const float scale_x = picture->width / shown->width;
   const float scale_y = picture->height / shown->height;
   view->pixel_width = scale_x;
   view->pixel_height = scale_y;
   view->viewport.x = picture->x - shown->x * scale_x;
   view->viewport.y = picture->y - shown->y * scale_y;
   view->viewport.width = GX_SCREEN_EFB_WIDTH * scale_x;
   view->viewport.height = GX_SCREEN_EFB_HEIGHT * scale_y;
   return true;
}
