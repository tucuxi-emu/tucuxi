/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/wpad.h"

#include <string.h>

#include <padscore/wpad.h>
#include <vpad/input.h>

static bool s_ready;

/* The GamePad's buttons, already in Wii Remote bits, written by the thread
 * that reads the GamePad and read by the guest thread in vm_wpad_poll(). One
 * aligned word, so each access is a single atomic load or store. */
#define GAMEPAD_PRESENT 0x80000000u
static uint32_t s_gamepad;

static uint32_t
map_gamepad(uint32_t hold)
{
   static const struct
   {
      uint32_t vpad;
      uint32_t wii;
   } map[] = {
      { VPAD_BUTTON_LEFT, WII_WPAD_BUTTON_LEFT },
      { VPAD_BUTTON_RIGHT, WII_WPAD_BUTTON_RIGHT },
      { VPAD_BUTTON_UP, WII_WPAD_BUTTON_UP },
      { VPAD_BUTTON_DOWN, WII_WPAD_BUTTON_DOWN },
      { VPAD_BUTTON_A, WII_WPAD_BUTTON_A },
      { VPAD_BUTTON_B, WII_WPAD_BUTTON_B },
      { VPAD_BUTTON_X, WII_WPAD_BUTTON_1 },
      { VPAD_BUTTON_Y, WII_WPAD_BUTTON_2 },
      { VPAD_BUTTON_PLUS, WII_WPAD_BUTTON_PLUS },
      { VPAD_BUTTON_MINUS, WII_WPAD_BUTTON_MINUS },
   };
   uint32_t buttons = 0;
   for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
      if ((hold & map[i].vpad) != 0) {
         buttons |= map[i].wii;
      }
   }
   return buttons;
}

void
vm_wpad_set_gamepad(bool present, uint32_t vpad_hold, bool home)
{
   const uint32_t value =
      present ? GAMEPAD_PRESENT | map_gamepad(vpad_hold) | (home ? WII_WPAD_BUTTON_HOME : 0u)
              : 0;
   __atomic_store_n(&s_gamepad, value, __ATOMIC_RELAXED);
}

/* Slot 0 without a real remote: the GamePad, if one is there. */
static void
update_gamepad_slot(wii_wpad *wpad)
{
   const uint32_t gamepad = __atomic_load_n(&s_gamepad, __ATOMIC_RELAXED);
   if ((gamepad & GAMEPAD_PRESENT) == 0) {
      wii_wpad_set_connected(wpad, 0, false);
      return;
   }
   wii_wpad_set_connected(wpad, 0, true);
   wii_wpad_set_buttons(wpad, 0, gamepad & ~GAMEPAD_PRESENT);
}

void
vm_wpad_init(wii_wpad *wpad)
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
vm_wpad_poll(wii_wpad *wpad)
{
   if (!s_ready || !wpad) {
      return;
   }

   for (unsigned channel = 0; channel < 4; channel++) {
      WPADExtensionType extension = WPAD_EXT_DEV_NOT_FOUND;
      const WPADError error = WPADProbe((WPADChan) channel, &extension);
      if (error != WPAD_ERROR_NONE) {
         if (channel == 0) {
            update_gamepad_slot(wpad);
         } else {
            wii_wpad_set_connected(wpad, channel, false);
         }
         continue;
      }

      WPADStatus status;
      memset(&status, 0, sizeof(status));
      WPADRead((WPADChan) channel, &status);
      update_slot(wpad, channel, &status, extension);
   }
}

void
vm_wpad_shutdown(void)
{
   if (s_ready) {
      WPADShutdown();
      s_ready = false;
   }
}
