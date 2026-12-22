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

/* Per channel: whether a remote was there at the last poll, whether it was
 * asked for its Nunchuk's data, and the polls left before its camera is
 * asked for again. */
#define CAMERA_RETRY_POLLS 64u
static struct
{
   bool connected;
   bool nunchuk;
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
 * accelerometer and the camera, and again until the camera is on. With a
 * Nunchuk its data joins them, which leaves room for the camera's basic
 * format only. */
static void
prepare_remote(unsigned channel, bool nunchuk)
{
   const WPADChan chan = (WPADChan) channel;
   const bool changed = s_remote[channel].nunchuk != nunchuk;
   if (!s_remote[channel].connected || changed) {
      s_remote[channel].connected = true;
      s_remote[channel].nunchuk = nunchuk;
      s_remote[channel].retry = 0;
   }
   if (WPADIsDpdEnabled(chan) && !changed) {
      return;
   }
   if (s_remote[channel].retry > 0) {
      s_remote[channel].retry--;
      return;
   }
   s_remote[channel].retry = CAMERA_RETRY_POLLS;
   WPADSetDataFormat(chan, nunchuk ? WPAD_FMT_NUNCHUK_ACC_DPD : WPAD_FMT_CORE_ACC_DPD);
   WPADControlDpd(chan, nunchuk ? WPAD_DPD_FMT_BASIC : WPAD_DPD_FMT_EXTENDED, NULL);
}

/* padscore's acceleration is relative to 0 g, in the remote's own units:
 * scale it to the calibration the virtual remote reports. */
static int16_t
scale_accel(int16_t value, int16_t unit, int one_g)
{
   return (int16_t) (value * one_g / (unit > 0 ? unit : one_g));
}

static bool
is_nunchuk(WPADExtensionType extension)
{
   return extension == WPAD_EXT_NUNCHUK || extension == WPAD_EXT_MPLUS_NUNCHUK;
}

static void
update_slot(wii_wpad *wpad, unsigned channel, const WPADStatus *status,
            WPADExtensionType extension)
{
   wii_wpad_set_connected(wpad, channel, true);
   wii_wpad_set_buttons(wpad, channel, status->buttons);
   WPADVec3D unit = { 0, 0, 0 };
   WPADGetAccGravityUnit((WPADChan) channel, WPAD_EXT_CORE, &unit);
   wii_wpad_set_accel(wpad, channel, scale_accel(status->acc.x, unit.x, WII_WPAD_ACCEL_1G),
                      scale_accel(status->acc.y, unit.y, WII_WPAD_ACCEL_1G),
                      scale_accel(status->acc.z, unit.z, WII_WPAD_ACCEL_1G));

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

   if (!is_nunchuk(extension)) {
      const bool classic = extension == WPAD_EXT_CLASSIC ||
                           extension == WPAD_EXT_MPLUS_CLASSIC;
      wii_wpad_set_extension(wpad, channel,
                             classic ? WII_WPAD_EXT_CLASSIC : WII_WPAD_EXT_NONE, 0);
   }
}

/* A stick value as the virtual Nunchuk's calibration has it. */
static int8_t
to_stick(int8_t value)
{
   return value > WII_WPAD_STICK_MAX ? WII_WPAD_STICK_MAX
        : value < -WII_WPAD_STICK_MAX ? -WII_WPAD_STICK_MAX : value;
}

static void
update_nunchuk(wii_wpad *wpad, unsigned channel, const WPADStatusNunchuk *status)
{
   wii_wpad_nunchuk nunchuk = {0};
   if ((status->core.buttons & WPAD_BUTTON_Z) != 0) {
      nunchuk.buttons |= WII_WPAD_EXT_BUTTON_Z;
   }
   if ((status->core.buttons & WPAD_BUTTON_C) != 0) {
      nunchuk.buttons |= WII_WPAD_EXT_BUTTON_C;
   }
   nunchuk.stick[0] = to_stick(status->stick.x);
   nunchuk.stick[1] = to_stick(status->stick.y);
   WPADVec3D unit = { 0, 0, 0 };
   WPADGetAccGravityUnit((WPADChan) channel, WPAD_EXT_NUNCHUK, &unit);
   nunchuk.accel[0] = scale_accel(status->acc.x, unit.x, WII_WPAD_NUNCHUK_ACCEL_1G);
   nunchuk.accel[1] = scale_accel(status->acc.y, unit.y, WII_WPAD_NUNCHUK_ACCEL_1G);
   nunchuk.accel[2] = scale_accel(status->acc.z, unit.z, WII_WPAD_NUNCHUK_ACCEL_1G);
   wii_wpad_set_nunchuk(wpad, channel, &nunchuk);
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
      const bool nunchuk = is_nunchuk(extension);
      prepare_remote(channel, nunchuk);
      /* WPADRead() writes the structure of the format in use, which can lag
       * behind the one asked for. A Nunchuk's starts with the core's. */
      union
      {
         WPADStatus core;
         WPADStatusNunchuk nunchuk;
         WPADStatusProController largest;
      } status;
      memset(&status, 0, sizeof(status));
      WPADRead((WPADChan) channel, &status.core);
      update_slot(wpad, channel, &status.core, extension);
      if (nunchuk && WPADGetDataFormat((WPADChan) channel) == WPAD_FMT_NUNCHUK_ACC_DPD) {
         update_nunchuk(wpad, channel, &status.nunchuk);
      }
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
