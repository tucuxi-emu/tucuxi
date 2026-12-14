/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief GX cull mode to GX2 rasterizer state.
 */

#include "gx/cull.h"

bool
gx_cull_rules_for(uint8_t cull_mode, gx_cull_rules *out)
{
   if (!out) {
      return false;
   }
   out->face = GX_CULL_FRONT_FACE;
   out->cull_front = false;
   out->cull_back = false;
   if (!GX_CULL_VERIFIED) {
      return true;
   }
   /* GX names the face it culls; GX2 takes the face it draws. */
   switch (cull_mode) {
   case GX_CULL_MODE_BACK:
      out->cull_back = true;
      break;
   case GX_CULL_MODE_FRONT:
      out->cull_front = true;
      break;
   case GX_CULL_MODE_ALL:
      out->cull_front = true;
      out->cull_back = true;
      break;
   case GX_CULL_MODE_NONE:
   default:
      break;
   }
   return true;
}
