/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wpad_wiiu.h"

#include <string.h>

#include <padscore/wpad.h>

static bool s_ready;

void
wpad_wiiu_init(wii_wpad *wpad)
{
   if (!wpad) {
      return;
   }
   WPADInit();
   for (unsigned channel = 0; channel < 4; channel++) {
      WPADSetDataFormat((WPADChan) channel, WPAD_FMT_CORE_ACC_DPD);
   }
   s_ready = true;
}

static void
update_slot(wii_wpad *wpad, unsigned channel, const WPADStatus *status,
            WPADExtensionType extension)
{
   wii_wpad_set_connected(wpad, channel, true);
   wii_wpad_set_buttons(wpad, channel, status->buttons);
   wii_wpad_set_accel(wpad, channel, status->acc.x, status->acc.y,
                      status->acc.z);

   if (status->ir[0].pixels != 0 || status->ir[0].id != 0) {
      wii_wpad_set_ir(wpad, channel, true, status->ir[0].pos.x,
                      status->ir[0].pos.y);
   } else {
      wii_wpad_set_ir(wpad, channel, false, 0, 0);
   }

   wii_wpad_extension model_extension = WII_WPAD_EXT_NONE;
   uint32_t extension_buttons = 0;
   if (extension == WPAD_EXT_NUNCHUK ||
       extension == WPAD_EXT_MPLUS_NUNCHUK) {
      model_extension = WII_WPAD_EXT_NUNCHUK;
      if ((status->buttons & WPAD_BUTTON_Z) != 0) {
         extension_buttons |= WII_WPAD_EXT_BUTTON_Z;
      }
      if ((status->buttons & WPAD_BUTTON_C) != 0) {
         extension_buttons |= WII_WPAD_EXT_BUTTON_C;
      }
   } else if (extension == WPAD_EXT_CLASSIC ||
              extension == WPAD_EXT_MPLUS_CLASSIC) {
      model_extension = WII_WPAD_EXT_CLASSIC;
   }
   wii_wpad_set_extension(wpad, channel, model_extension, extension_buttons);
}

void
wpad_wiiu_poll(wii_wpad *wpad)
{
   if (!s_ready || !wpad) {
      return;
   }

   for (unsigned channel = 0; channel < 4; channel++) {
      WPADExtensionType extension = WPAD_EXT_DEV_NOT_FOUND;
      const WPADError error = WPADProbe((WPADChan) channel, &extension);
      if (error != WPAD_ERROR_NONE) {
         wii_wpad_set_connected(wpad, channel, false);
         continue;
      }

      WPADStatus status;
      memset(&status, 0, sizeof(status));
      WPADRead((WPADChan) channel, &status);
      update_slot(wpad, channel, &status, extension);
   }
}

void
wpad_wiiu_shutdown(void)
{
   if (s_ready) {
      WPADShutdown();
      s_ready = false;
   }
}
