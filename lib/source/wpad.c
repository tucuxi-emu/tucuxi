/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/wpad.h"

#include <math.h>
#include <string.h>

#include <coreinit/mutex.h>
#include <padscore/wpad.h>
#include <vpad/input.h>

static bool s_ready;

/* The GamePad as the guest's Wii Remote sees it, written by the thread that
 * reads the GamePad and read by the guest thread in vm_wpad_poll(). */
typedef struct gamepad_state
{
   bool present;
   uint32_t buttons;   /* WII_WPAD_BUTTON_* */
   int16_t accel[3];   /* the Wii Remote's axes and units */
   bool pointer;       /* the remote points at the screen */
   float x, y;         /* where: 0 to 1 */
   uint32_t sequence;  /* counts the updates */
} gamepad_state;

static OSMutex s_gamepad_lock;
static gamepad_state s_gamepad;
/* The update slot 0 already shows, or 0 (guest thread). */
static uint32_t s_gamepad_shown;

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
      { VPAD_BUTTON_TV, WII_WPAD_BUTTON_HOME },
      /* Within reach while a thumb is on the touchscreen. */
      { VPAD_BUTTON_R, WII_WPAD_BUTTON_A },
      { VPAD_BUTTON_ZR, WII_WPAD_BUTTON_B },
   };
   uint32_t buttons = 0;
   for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
      if ((hold & map[i].vpad) != 0) {
         buttons |= map[i].wii;
      }
   }
   return buttons;
}

static int16_t
to_accel(float g)
{
   const float limit = 5.0f; /* the remote's ten bits saturate here */
   const float clamped = g > limit ? limit : (g < -limit ? -limit : g);
   return (int16_t) lrintf(clamped * (float) WII_WPAD_ACCEL_1G);
}

/* A touch on the picture moves the pointer there, and it stays when the
 * finger lifts, so a button can follow. A touch beside the picture points
 * away from the screen. */
static void
update_pointer(gamepad_state *state, const VPADTouchData *raw, const vm_rect *picture)
{
   VPADTouchData touch = *raw;
   if (!raw->touched || raw->validity != VPAD_VALID || !picture ||
       picture->width <= 0.0f || picture->height <= 0.0f) {
      return;
   }
   VPADGetTPCalibratedPointEx(VPAD_CHAN_0, VPAD_TP_854X480, &touch, raw);
   const float x = ((float) touch.x - picture->x) / picture->width;
   const float y = ((float) touch.y - picture->y) / picture->height;
   state->pointer = x >= 0.0f && x <= 1.0f && y >= 0.0f && y <= 1.0f;
   if (state->pointer) {
      state->x = x;
      state->y = y;
   }
}

void
vm_wpad_set_gamepad(const VPADStatus *status, const vm_rect *picture)
{
   if (!s_ready) {
      return;
   }
   gamepad_state next = s_gamepad; /* only this thread writes it */
   next.present = status != NULL;
   if (status) {
      next.buttons = map_gamepad(status->hold);
      /* VPAD's axes, as KPAD's: x to the right, y out of the screen's back,
       * z towards the player. The remote's: x to the left, y towards its
       * front, z out of its buttons; at rest it reads +1 g upwards. */
      next.accel[0] = to_accel(-status->accelerometer.acc.x);
      next.accel[1] = to_accel(status->accelerometer.acc.z);
      next.accel[2] = to_accel(-status->accelerometer.acc.y);
      update_pointer(&next, &status->tpNormal, picture);
   } else {
      next.pointer = false;
   }
   next.sequence = next.sequence + 1u ? next.sequence + 1u : 1u;
   OSLockMutex(&s_gamepad_lock);
   s_gamepad = next;
   OSUnlockMutex(&s_gamepad_lock);
}

/* Slot 0 without a real remote: the GamePad, if one is there. */
static void
update_gamepad_slot(wii_wpad *wpad)
{
   OSLockMutex(&s_gamepad_lock);
   const gamepad_state state = s_gamepad;
   OSUnlockMutex(&s_gamepad_lock);
   if (state.sequence != 0 && state.sequence == s_gamepad_shown) {
      return; /* polled far more often than the GamePad is read */
   }
   s_gamepad_shown = state.sequence;

   wii_wpad_set_connected(wpad, 0, state.present);
   if (!state.present) {
      return;
   }
   wii_wpad_set_buttons(wpad, 0, state.buttons);
   wii_wpad_set_accel(wpad, 0, state.accel[0], state.accel[1], state.accel[2]);
   wii_wpad_set_pointer(wpad, 0, state.pointer, state.x, state.y);
}

/* Per channel: whether a remote was there at the last poll, and the polls
 * left before its camera is asked for again. */
#define CAMERA_RETRY_POLLS 64u
static struct
{
   bool connected;
   unsigned retry;
} s_remote[4];

void
vm_wpad_init(wii_wpad *wpad)
{
   if (!wpad) {
      return;
   }
   OSInitMutex(&s_gamepad_lock);
   memset(&s_gamepad, 0, sizeof(s_gamepad));
   s_gamepad_shown = 0;
   memset(s_remote, 0, sizeof(s_remote));
   WPADInit();
   for (unsigned channel = 0; channel < 4; channel++) {
      WPADSetDataFormat((WPADChan) channel, WPAD_FMT_CORE_ACC_DPD);
   }
   WPADSetSensorBar(TRUE);
   s_ready = true;
}

/* A remote that has just connected reports its buttons only: ask for the
 * accelerometer and the camera, and again until the camera is on. */
static void
prepare_remote(unsigned channel)
{
   const WPADChan chan = (WPADChan) channel;
   if (!s_remote[channel].connected) {
      s_remote[channel].connected = true;
      s_remote[channel].retry = 0;
   }
   if (WPADIsDpdEnabled(chan)) {
      return;
   }
   if (s_remote[channel].retry > 0) {
      s_remote[channel].retry--;
      return;
   }
   s_remote[channel].retry = CAMERA_RETRY_POLLS;
   WPADSetDataFormat(chan, WPAD_FMT_CORE_ACC_DPD);
   WPADControlDpd(chan, WPAD_DPD_FMT_EXTENDED, NULL);
}

/* padscore's acceleration is relative to 0 g, in the remote's own units:
 * scale it to the calibration the virtual remote reports. */
static int16_t
scale_accel(int16_t value, int16_t unit)
{
   const int one_g = unit > 0 ? unit : WII_WPAD_ACCEL_1G;
   return (int16_t) (value * WII_WPAD_ACCEL_1G / one_g);
}

static void
update_slot(wii_wpad *wpad, unsigned channel, const WPADStatus *status,
            WPADExtensionType extension)
{
   wii_wpad_set_connected(wpad, channel, true);
   wii_wpad_set_buttons(wpad, channel, status->buttons);
   WPADVec3D unit = { 0, 0, 0 };
   WPADGetAccGravityUnit((WPADChan) channel, WPAD_EXT_CORE, &unit);
   wii_wpad_set_accel(wpad, channel, scale_accel(status->acc.x, unit.x),
                      scale_accel(status->acc.y, unit.y),
                      scale_accel(status->acc.z, unit.z));

   wii_wpad_ir_dot dots[WII_WPAD_IR_DOTS] = { { 0 } };
   for (unsigned i = 0; i < WII_WPAD_IR_DOTS; i++) {
      const WPADIRDot *dot = &status->ir[i];
      if (dot->pixels != 0 && dot->pos.x >= 0 && dot->pos.y >= 0) {
         dots[i].visible = true;
         dots[i].x = (uint16_t) dot->pos.x;
         dots[i].y = (uint16_t) dot->pos.y;
         dots[i].size = (uint8_t) (dot->pixels > 15u ? 15u : dot->pixels);
      }
   }
   wii_wpad_set_ir_dots(wpad, channel, dots);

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
         s_remote[channel].connected = false;
         if (channel == 0) {
            update_gamepad_slot(wpad);
         } else {
            wii_wpad_set_connected(wpad, channel, false);
         }
         continue;
      }

      if (channel == 0) {
         s_gamepad_shown = 0; /* the slot is the real remote's now */
      }
      prepare_remote(channel);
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
