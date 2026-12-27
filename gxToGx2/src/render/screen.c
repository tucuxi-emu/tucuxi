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

/* An edge at `value`, to the nearest pixel within low..high. */
static float
edge(float value, float low, float high)
{
   return value <= low ? low : value >= high ? high : whole(value);
}

bool
gx_screen_scissor(const gx_screen_view *view, const gx_scissor *scissor, gx_screen_rect *out)
{
   const gx_screen_rect *picture = &view->picture;
   const float right = picture->x + picture->width;
   const float bottom = picture->y + picture->height;
   const float x = view->viewport.x + (float) scissor->x * view->pixel_width;
   const float y = view->viewport.y + (float) scissor->y * view->pixel_height;
   out->x = edge(x, picture->x, right);
   out->y = edge(y, picture->y, bottom);
   out->width = edge(x + (float) scissor->width * view->pixel_width, picture->x, right) - out->x;
   out->height =
      edge(y + (float) scissor->height * view->pixel_height, picture->y, bottom) - out->y;
   return out->width > 0.0f && out->height > 0.0f;
}
