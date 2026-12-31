/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/pad_map.h"

#include <math.h>
#include <string.h>

/* A stick this close to its centre is at rest; the rest of its travel is
 * stretched to the full range, so it starts from 0. */
#define DEAD_ZONE 0.12f
/* Where a stick starts and stops pressing a direction. Each axis is judged on
 * its own, which gives diagonals between 30 and 60 degrees. */
#define DPAD_PRESS 0.5f
#define DPAD_RELEASE 0.4f
/* The remote's ten bits saturate here. */
#define ACCEL_LIMIT 5.0f

#define DPAD_VERTICAL (WII_WPAD_BUTTON_UP | WII_WPAD_BUTTON_DOWN)
#define DPAD_HORIZONTAL (WII_WPAD_BUTTON_LEFT | WII_WPAD_BUTTON_RIGHT)

void
wii_pad_map_defaults(wii_pad_map *map)
{
   memset(map, 0, sizeof(*map));
   map->orientation = WII_PAD_UPRIGHT;
   map->stick[0] = WII_PAD_STICK_NUNCHUK;
   map->stick[1] = WII_PAD_STICK_DPAD;
   map->button[WII_PAD_A] = WII_PAD_TARGET_A;
   map->button[WII_PAD_B] = WII_PAD_TARGET_B;
   map->button[WII_PAD_X] = WII_PAD_TARGET_1;
   map->button[WII_PAD_Y] = WII_PAD_TARGET_2;
   map->button[WII_PAD_L] = WII_PAD_TARGET_NUNCHUK_C;
   map->button[WII_PAD_ZL] = WII_PAD_TARGET_NUNCHUK_Z;
   /* Within reach while a thumb is on the touchscreen. */
   map->button[WII_PAD_R] = WII_PAD_TARGET_A;
   map->button[WII_PAD_ZR] = WII_PAD_TARGET_B;
   map->button[WII_PAD_PLUS] = WII_PAD_TARGET_PLUS;
   map->button[WII_PAD_MINUS] = WII_PAD_TARGET_MINUS;
   map->button[WII_PAD_TV] = WII_PAD_TARGET_HOME;
}

bool
wii_pad_map_has_nunchuk(const wii_pad_map *map)
{
   if (map->stick[0] == WII_PAD_STICK_NUNCHUK || map->stick[1] == WII_PAD_STICK_NUNCHUK) {
      return true;
   }
   for (unsigned i = 0; i < WII_PAD_BUTTON_COUNT; i++) {
      if (map->button[i] == WII_PAD_TARGET_NUNCHUK_C ||
          map->button[i] == WII_PAD_TARGET_NUNCHUK_Z) {
         return true;
      }
   }
   return false;
}

static void
press(wii_pad_target target, wii_pad_remote *remote)
{
   static const uint32_t buttons[WII_PAD_TARGET_COUNT] = {
      [WII_PAD_TARGET_A] = WII_WPAD_BUTTON_A,
      [WII_PAD_TARGET_B] = WII_WPAD_BUTTON_B,
      [WII_PAD_TARGET_1] = WII_WPAD_BUTTON_1,
      [WII_PAD_TARGET_2] = WII_WPAD_BUTTON_2,
      [WII_PAD_TARGET_PLUS] = WII_WPAD_BUTTON_PLUS,
      [WII_PAD_TARGET_MINUS] = WII_WPAD_BUTTON_MINUS,
      [WII_PAD_TARGET_HOME] = WII_WPAD_BUTTON_HOME,
      [WII_PAD_TARGET_UP] = WII_WPAD_BUTTON_UP,
      [WII_PAD_TARGET_DOWN] = WII_WPAD_BUTTON_DOWN,
      [WII_PAD_TARGET_LEFT] = WII_WPAD_BUTTON_LEFT,
      [WII_PAD_TARGET_RIGHT] = WII_WPAD_BUTTON_RIGHT,
   };
   if (target == WII_PAD_TARGET_NUNCHUK_C) {
      remote->nunchuk.buttons |= WII_WPAD_EXT_BUTTON_C;
   } else if (target == WII_PAD_TARGET_NUNCHUK_Z) {
      remote->nunchuk.buttons |= WII_WPAD_EXT_BUTTON_Z;
   } else {
      remote->buttons |= buttons[target];
   }
}

/* The direction one axis presses, given those it already holds. */
static uint32_t
axis_direction(float value, uint32_t held, uint32_t negative, uint32_t positive)
{
   if (value > ((held & positive) != 0 ? DPAD_RELEASE : DPAD_PRESS)) {
      return positive;
   }
   if (-value > ((held & negative) != 0 ? DPAD_RELEASE : DPAD_PRESS)) {
      return negative;
   }
   return 0;
}

/* The directions the player presses, on the remote as it is held. With its
 * front end to the player's left, the remote's up is the player's left. */
static uint32_t
turn_dpad(wii_pad_orientation orientation, uint32_t pressed)
{
   if (orientation != WII_PAD_SIDEWAYS) {
      return pressed;
   }
   uint32_t turned = 0;
   turned |= (pressed & WII_WPAD_BUTTON_LEFT) != 0 ? WII_WPAD_BUTTON_UP : 0;
   turned |= (pressed & WII_WPAD_BUTTON_RIGHT) != 0 ? WII_WPAD_BUTTON_DOWN : 0;
   turned |= (pressed & WII_WPAD_BUTTON_UP) != 0 ? WII_WPAD_BUTTON_RIGHT : 0;
   turned |= (pressed & WII_WPAD_BUTTON_DOWN) != 0 ? WII_WPAD_BUTTON_LEFT : 0;
   return turned;
}

static uint32_t
cancel_opposites(uint32_t buttons)
{
   if ((buttons & DPAD_VERTICAL) == DPAD_VERTICAL) {
      buttons &= ~DPAD_VERTICAL;
   }
   if ((buttons & DPAD_HORIZONTAL) == DPAD_HORIZONTAL) {
      buttons &= ~DPAD_HORIZONTAL;
   }
   return buttons;
}

static int16_t
to_accel(float g)
{
   const float clamped = g > ACCEL_LIMIT ? ACCEL_LIMIT : (g < -ACCEL_LIMIT ? -ACCEL_LIMIT : g);
   return (int16_t) lrintf(clamped * (float) WII_WPAD_ACCEL_1G);
}

/* Sideways, the remote's left side faces the player and its front the
 * player's left. */
static void
turn_accel(wii_pad_orientation orientation, const float upright[3], int16_t accel[3])
{
   const bool sideways = orientation == WII_PAD_SIDEWAYS;
   accel[0] = to_accel(sideways ? -upright[1] : upright[0]);
   accel[1] = to_accel(sideways ? upright[0] : upright[1]);
   accel[2] = to_accel(upright[2]);
}

static float
stick_length(const float stick[2])
{
   return sqrtf(stick[0] * stick[0] + stick[1] * stick[1]);
}

static void
move_nunchuk(const float stick[2], int8_t out[2])
{
   const float length = stick_length(stick);
   if (!(length > DEAD_ZONE)) {
      return; /* it is at rest already */
   }
   const float reach = length > 1.0f ? 1.0f : length;
   const float scale =
      (reach - DEAD_ZONE) / (1.0f - DEAD_ZONE) / length * (float) WII_WPAD_STICK_MAX;
   out[0] = (int8_t) lrintf(stick[0] * scale);
   out[1] = (int8_t) lrintf(stick[1] * scale);
}

/* TV as HOME. TV with another button belongs to the Wii U:
 * Aroma's screenshot plugin uses TV and left. Whether TV is alone is only
 * known when it is let go, so HOME waits until then. Takes TV, and what was
 * held with it, out of the sample's buttons; returns whether HOME is held. */
static bool
tv_home(wii_pad_memory *memory, uint32_t *buttons, uint32_t *dpad)
{
   const bool tv = (*buttons & (1u << WII_PAD_TV)) != 0;
   *buttons &= ~(1u << WII_PAD_TV);
   memory->blocked_buttons &= *buttons;
   memory->blocked_dpad &= *dpad;
   if (tv) {
      memory->blocked_buttons |= *buttons;
      memory->blocked_dpad |= *dpad;
      memory->tv_combination = memory->tv_combination || (*buttons | *dpad) != 0;
      memory->tv_alone = !memory->tv_combination;
      memory->home = 0;
   } else {
      if (memory->tv_alone) {
         memory->home = WII_PAD_HOME_SAMPLES;
      }
      memory->tv_alone = false;
      memory->tv_combination = false;
   }
   *buttons &= ~memory->blocked_buttons;
   *dpad &= ~memory->blocked_dpad;
   if (memory->home == 0) {
      return false;
   }
   memory->home--;
   return true;
}

void
wii_pad_map_apply(const wii_pad_map *map, const wii_pad_state *pad,
                  wii_pad_memory *memory, wii_pad_remote *remote)
{
   memset(remote, 0, sizeof(*remote));
   remote->nunchuk.accel[2] = WII_WPAD_NUNCHUK_ACCEL_1G;
   remote->nunchuk_connected = wii_pad_map_has_nunchuk(map);

   uint32_t buttons = pad->buttons;
   uint32_t directions = pad->dpad & (DPAD_VERTICAL | DPAD_HORIZONTAL);
   const bool home = map->button[WII_PAD_TV] == WII_PAD_TARGET_HOME &&
                     tv_home(memory, &buttons, &directions);
   const float *nunchuk = NULL;
   for (unsigned i = 0; i < 2; i++) {
      const float *stick = pad->stick[i];
      uint32_t held = 0;
      if (map->stick[i] == WII_PAD_STICK_DPAD) {
         held = axis_direction(stick[0], memory->held[i], WII_WPAD_BUTTON_LEFT,
                               WII_WPAD_BUTTON_RIGHT) |
                axis_direction(stick[1], memory->held[i], WII_WPAD_BUTTON_DOWN,
                               WII_WPAD_BUTTON_UP);
      } else if (map->stick[i] == WII_PAD_STICK_NUNCHUK &&
                 (!nunchuk || stick_length(stick) > stick_length(nunchuk))) {
         nunchuk = stick;
      }
      memory->held[i] = held;
      directions |= held;
   }

   remote->buttons = turn_dpad(map->orientation, directions);
   for (unsigned i = 0; i < WII_PAD_BUTTON_COUNT; i++) {
      if ((buttons & (1u << i)) != 0) {
         press(map->button[i], remote);
      }
   }
   if (home) {
      press(WII_PAD_TARGET_HOME, remote);
   }
   remote->buttons = cancel_opposites(remote->buttons);
   if (nunchuk) {
      move_nunchuk(nunchuk, remote->nunchuk.stick);
   }
   turn_accel(map->orientation, pad->accel, remote->accel);
}

bool
wii_pad_command(bool *held, uint32_t *buttons)
{
   const uint32_t command = 1u << WII_PAD_ZL | 1u << WII_PAD_ZR | 1u << WII_PAD_MINUS;
   const uint32_t pressed = *buttons & command;
   const bool given = !*held && pressed == command;
   if (given) {
      *held = true;
   } else if (pressed == 0) {
      *held = false;
   }
   if (*held) {
      *buttons &= ~command;
   }
   return given;
}
