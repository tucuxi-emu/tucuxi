/* SPDX-License-Identifier: GPL-2.0-or-later */
/* GX cull modes to GX2 rasterizer state. */
#include "test.h"

#include <stddef.h>

#include "gx/cull.h"

GX_TEST(cull_front_face_values_match_gx2)
{
   /* wut's GX2FrontFace values; the stub header must agree. */
   GX_CHECK(GX2_FRONT_FACE_CCW == 0);
   GX_CHECK(GX2_FRONT_FACE_CW == 1);
}

GX_TEST(cull_is_off_until_the_winding_is_verified)
{
   /* No hardware has checked the face direction yet: drawing every face
    * is the safe translation, so nothing is culled for any mode. */
   GX_CHECK(!GX_CULL_VERIFIED);
   gx_cull_rules state;
   for (unsigned mode = 0; mode < 4; mode++) {
      GX_CHECK(gx_cull_rules_for((uint8_t) mode, &state));
      GX_CHECK(!state.cull_front);
      GX_CHECK(!state.cull_back);
      GX_CHECK(state.face == GX2_FRONT_FACE_CCW);
   }
   GX_CHECK(!gx_cull_rules_for(0, NULL));
}
