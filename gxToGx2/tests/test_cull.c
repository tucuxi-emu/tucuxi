/* SPDX-License-Identifier: GPL-2.0-or-later */
/* GX cull modes to GX2 rasterizer state. */
#include "test.h"

#include <stdbool.h>
#include <stddef.h>

#include "gx/cull.h"

GX_TEST(cull_front_face_values_match_gx2)
{
   /* wut's GX2FrontFace values; the stub header must agree. */
   GX_CHECK(GX2_FRONT_FACE_CCW == 0);
   GX_CHECK(GX2_FRONT_FACE_CW == 1);
}

GX_TEST(cull_hides_the_face_gx_names)
{
   /* GEN_MODE's numbers: 1 culls back faces, 2 front ones. libogc's gx.h:
    * GX's front faces are the clockwise ones as seen by the viewer. */
   static const struct
   {
      bool front, back;
   } expected[4] = { { false, false }, { false, true }, { true, false }, { true, true } };
   gx_cull_rules state;
   for (unsigned mode = 0; mode < 4; mode++) {
      GX_CHECK(gx_cull_rules_for((uint8_t) mode, &state));
      GX_CHECK(state.face == GX2_FRONT_FACE_CW);
      GX_CHECK(state.cull_front == expected[mode].front);
      GX_CHECK(state.cull_back == expected[mode].back);
   }
   GX_CHECK(!gx_cull_rules_for(0, NULL));
}
