/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/wpad.h"

#include <stdio.h>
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
   wii_pad_remote remote;
   bool pointer;       /* the remote points at the screen */
   float x, y;         /* where: 0 to 1 */
   uint32_t sequence;  /* counts the updates */
} gamepad_state;

static OSMutex s_gamepad_lock;
static gamepad_state s_gamepad;
/* The update slot 0 already shows, or 0 (guest thread). */
static uint32_t s_gamepad_shown;

/* What the GamePad's buttons and sticks do, and the directions its sticks hold
 * (the thread that reads the GamePad). */
static wii_pad_map s_gamepad_map;
static wii_pad_memory s_gamepad_memory;

/* A command to Tucuxi itself (the same thread). */
static bool s_command_watched;
static bool s_command_held;
static bool s_command_given;

static uint32_t
gamepad_buttons(uint32_t hold)
{
   static const uint32_t vpad[WII_PAD_BUTTON_COUNT] = {
      [WII_PAD_A] = VPAD_BUTTON_A,
      [WII_PAD_B] = VPAD_BUTTON_B,
      [WII_PAD_X] = VPAD_BUTTON_X,
      [WII_PAD_Y] = VPAD_BUTTON_Y,
      [WII_PAD_L] = VPAD_BUTTON_L,
      [WII_PAD_R] = VPAD_BUTTON_R,
      [WII_PAD_ZL] = VPAD_BUTTON_ZL,
      [WII_PAD_ZR] = VPAD_BUTTON_ZR,
      [WII_PAD_PLUS] = VPAD_BUTTON_PLUS,
      [WII_PAD_MINUS] = VPAD_BUTTON_MINUS,
      [WII_PAD_TV] = VPAD_BUTTON_TV,
      [WII_PAD_LEFT_STICK_CLICK] = VPAD_BUTTON_STICK_L,
      [WII_PAD_RIGHT_STICK_CLICK] = VPAD_BUTTON_STICK_R,
   };
   uint32_t buttons = 0;
   for (unsigned i = 0; i < WII_PAD_BUTTON_COUNT; i++) {
      if ((hold & vpad[i]) != 0) {
         buttons |= 1u << i;
      }
   }
   return buttons;
}

static uint32_t
gamepad_dpad(uint32_t hold)
{
   uint32_t directions = 0;
   directions |= (hold & VPAD_BUTTON_LEFT) != 0 ? WII_WPAD_BUTTON_LEFT : 0;
   directions |= (hold & VPAD_BUTTON_RIGHT) != 0 ? WII_WPAD_BUTTON_RIGHT : 0;
   directions |= (hold & VPAD_BUTTON_UP) != 0 ? WII_WPAD_BUTTON_UP : 0;
   directions |= (hold & VPAD_BUTTON_DOWN) != 0 ? WII_WPAD_BUTTON_DOWN : 0;
   return directions;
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
vm_wpad_set_gamepad_map(const wii_pad_map *map)
{
   s_gamepad_map = *map;
   memset(&s_gamepad_memory, 0, sizeof(s_gamepad_memory));
}

void
vm_wpad_watch_command(bool on)
{
   s_command_watched = on;
   s_command_held = false;
   s_command_given = false;
}

bool
vm_wpad_take_command(void)
{
   const bool given = s_command_given;
   s_command_given = false;
   return given;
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
      /* VPAD's axes, as KPAD's: x to the right, y out of the screen's back,
       * z towards the player. An upright remote's: x to the left, y towards
       * its front, z out of its buttons; at rest it reads +1 g upwards. */
      uint32_t buttons = gamepad_buttons(status->hold);
      if (s_command_watched && wii_pad_command(&s_command_held, &buttons)) {
         s_command_given = true;
      }
      const wii_pad_state pad = {
         .buttons = buttons,
         .dpad = gamepad_dpad(status->hold),
         .stick = { { status->leftStick.x, status->leftStick.y },
                    { status->rightStick.x, status->rightStick.y } },
         .accel = { -status->accelerometer.acc.x, status->accelerometer.acc.z,
                    -status->accelerometer.acc.y },
      };
      wii_pad_map_apply(&s_gamepad_map, &pad, &s_gamepad_memory, &next.remote);
      update_pointer(&next, &status->tpNormal, picture);
   } else {
      next.pointer = false;
      memset(&s_gamepad_memory, 0, sizeof(s_gamepad_memory));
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
   const wii_pad_remote *remote = &state.remote;
   wii_wpad_set_buttons(wpad, 0, remote->buttons);
   wii_wpad_set_accel(wpad, 0, remote->accel[0], remote->accel[1], remote->accel[2]);
   if (remote->nunchuk_connected) {
      wii_wpad_set_nunchuk(wpad, 0, &remote->nunchuk);
   } else {
      wii_wpad_set_extension(wpad, 0, WII_WPAD_EXT_NONE, 0);
   }
   wii_wpad_set_pointer(wpad, 0, state.pointer, state.x, state.y);
}

/* The GamePad's HOME, for the real remote in slot 0: that remote's own HOME
 * opens the Wii U's HOME Menu, so the guest would have none. */
static uint32_t
gamepad_home(void)
{
   OSLockMutex(&s_gamepad_lock);
   const uint32_t home =
      s_gamepad.present ? s_gamepad.remote.buttons & WII_WPAD_BUTTON_HOME : 0;
   OSUnlockMutex(&s_gamepad_lock);
   return home;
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
   /* For the report: the polls that found a remote, a Nunchuk's data and an
    * infrared dot, and the last extension, format and dot. */
   uint32_t polls, nunchuk_polls, dot_polls;
   int extension, format;
   WPADIRDot dot;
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
   wii_pad_map map;
   wii_pad_map_defaults(&map);
   vm_wpad_set_gamepad_map(&map);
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
   const WPADDataFormat format = nunchuk ? WPAD_FMT_NUNCHUK_ACC_DPD : WPAD_FMT_CORE_ACC_DPD;
   if (!s_remote[channel].connected || s_remote[channel].nunchuk != nunchuk) {
      s_remote[channel].connected = true;
      s_remote[channel].nunchuk = nunchuk;
      s_remote[channel].retry = 0;
   }
   /* Both requests are refused while the remote is busy. */
   if (WPADIsDpdEnabled(chan) && WPADGetDataFormat(chan) == format) {
      return;
   }
   if (s_remote[channel].retry > 0) {
      s_remote[channel].retry--;
      return;
   }
   s_remote[channel].retry = CAMERA_RETRY_POLLS;
   WPADSetDataFormat(chan, format);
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

/* Whether the camera sees a dot. Its basic format, the one that fits beside a
 * Nunchuk's data, has no sizes, so there the position has to tell: a Wii U
 * gives (0, 767) for a dot that is not there. */
static bool
dot_visible(const WPADIRDot *dot, bool sized)
{
   if (dot->pos.x < 0 || dot->pos.y < 0) {
      return false;
   }
   return dot->pixels != 0 ||
          (!sized && dot->pos.x < WII_WPAD_IR_WIDTH - 1 &&
           dot->pos.y < WII_WPAD_IR_HEIGHT &&
           (dot->pos.x != 0 ||
            (dot->pos.y != 0 && dot->pos.y != WII_WPAD_IR_HEIGHT - 1)));
}

static void
update_slot(wii_wpad *wpad, unsigned channel, const WPADStatus *status,
            WPADExtensionType extension)
{
   wii_wpad_set_connected(wpad, channel, true);
   wii_wpad_set_buttons(wpad, channel,
                        status->buttons | (channel == 0 ? gamepad_home() : 0));
   WPADVec3D unit = { 0, 0, 0 };
   WPADGetAccGravityUnit((WPADChan) channel, WPAD_EXT_CORE, &unit);
   wii_wpad_set_accel(wpad, channel, scale_accel(status->acc.x, unit.x, WII_WPAD_ACCEL_1G),
                      scale_accel(status->acc.y, unit.y, WII_WPAD_ACCEL_1G),
                      scale_accel(status->acc.z, unit.z, WII_WPAD_ACCEL_1G));

   wii_wpad_ir_dot dots[WII_WPAD_IR_DOTS] = { { 0 } };
   for (unsigned i = 0; i < WII_WPAD_IR_DOTS; i++) {
      const WPADIRDot *dot = &status->ir[i];
      if (dot_visible(dot, !is_nunchuk(extension))) {
         dots[i].visible = true;
         dots[i].x = (uint16_t) dot->pos.x;
         dots[i].y = (uint16_t) dot->pos.y;
         dots[i].size = (uint8_t) (dot->pixels > 15u  ? 15u
                                   : dot->pixels == 0 ? 3u
                                                      : dot->pixels);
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
      s_remote[channel].polls++;
      s_remote[channel].extension = (int) extension;
      s_remote[channel].format = (int) WPADGetDataFormat((WPADChan) channel);
      if (wpad->slots[channel].ir_valid || s_remote[channel].dot_polls == 0) {
         s_remote[channel].dot = status.core.ir[0];
      }
      s_remote[channel].dot_polls += wpad->slots[channel].ir_valid ? 1u : 0u;
      if (nunchuk && s_remote[channel].format == WPAD_FMT_NUNCHUK_ACC_DPD) {
         s_remote[channel].nunchuk_polls++;
         update_nunchuk(wpad, channel, &status.nunchuk);
      }
   }
}

void
vm_wpad_report(char *text, size_t size)
{
   size_t used = 0;
   if (size > 0) {
      text[0] = '\0';
   }
   for (unsigned channel = 0; channel < 4 && used < size; channel++) {
      if (s_remote[channel].polls == 0) {
         continue;
      }
      const int written = snprintf(
         text + used, size - used,
         "wpad remote=%u polls=%u nunchuk=%u pointer=%u extension=%d format=%d "
         "dot=%d,%d size=%u\n",
         channel, (unsigned) s_remote[channel].polls,
         (unsigned) s_remote[channel].nunchuk_polls,
         (unsigned) s_remote[channel].dot_polls, s_remote[channel].extension,
         s_remote[channel].format, s_remote[channel].dot.pos.x, s_remote[channel].dot.pos.y,
         (unsigned) s_remote[channel].dot.pixels);
      if (written < 0) {
         return;
      }
      used += (size_t) written;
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
