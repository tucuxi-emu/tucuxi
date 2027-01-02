/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <math.h>
#include <string.h>

#include "wii/pad_map.h"

#define LEFT WII_WPAD_BUTTON_LEFT
#define RIGHT WII_WPAD_BUTTON_RIGHT
#define UP WII_WPAD_BUTTON_UP
#define DOWN WII_WPAD_BUTTON_DOWN

/* One sample with no history. */
static wii_pad_remote
apply(const wii_pad_map *map, const wii_pad_state *pad)
{
   wii_pad_memory memory = {0};
   wii_pad_remote remote;
   wii_pad_map_apply(map, pad, &memory, &remote);
   return remote;
}

/* The directions the left stick presses, keeping its history. */
static uint32_t
push_left(const wii_pad_map *map, wii_pad_memory *memory, float x, float y)
{
   const wii_pad_state pad = {.stick = {{x, y}, {0.0f, 0.0f}}};
   wii_pad_remote remote;
   wii_pad_map_apply(map, &pad, memory, &remote);
   return remote.buttons;
}

WII_TEST(pad_map_defaults_press_what_each_button_pressed_before)
{
   /* The table vm/wpad.h had before the mapping could be changed, and the
    * Nunchuk's buttons on L and ZL. */
   static const struct
   {
      wii_pad_button button;
      uint32_t wii;
      uint32_t nunchuk;
   } expected[WII_PAD_BUTTON_COUNT] = {
      {WII_PAD_A, WII_WPAD_BUTTON_A, 0},
      {WII_PAD_B, WII_WPAD_BUTTON_B, 0},
      {WII_PAD_X, WII_WPAD_BUTTON_1, 0},
      {WII_PAD_Y, WII_WPAD_BUTTON_2, 0},
      {WII_PAD_R, WII_WPAD_BUTTON_A, 0},
      {WII_PAD_ZR, WII_WPAD_BUTTON_B, 0},
      {WII_PAD_PLUS, WII_WPAD_BUTTON_PLUS, 0},
      {WII_PAD_MINUS, WII_WPAD_BUTTON_MINUS, 0},
      {WII_PAD_TV, 0, 0}, /* HOME, once let go: see the tests below */
      {WII_PAD_L, 0, WII_WPAD_EXT_BUTTON_C},
      {WII_PAD_ZL, 0, WII_WPAD_EXT_BUTTON_Z},
      {WII_PAD_LEFT_STICK_CLICK, 0, 0},
      {WII_PAD_RIGHT_STICK_CLICK, 0, 0},
   };
   wii_pad_map map;
   wii_pad_map_defaults(&map);
   for (unsigned i = 0; i < WII_PAD_BUTTON_COUNT; i++) {
      const wii_pad_state pad = {.buttons = 1u << expected[i].button};
      const wii_pad_remote remote = apply(&map, &pad);
      WII_CHECK_U32(remote.buttons, expected[i].wii);
      WII_CHECK_U32(remote.nunchuk.buttons, expected[i].nunchuk);
   }
   static const uint32_t directions[] = {LEFT, RIGHT, UP, DOWN, UP | LEFT};
   for (unsigned i = 0; i < sizeof(directions) / sizeof(directions[0]); i++) {
      const wii_pad_state pad = {.dpad = directions[i]};
      WII_CHECK_U32(apply(&map, &pad).buttons, directions[i]);
   }
}

WII_TEST(pad_map_sideways_turns_the_dpad)
{
   static const struct
   {
      uint32_t player;
      uint32_t remote;
   } turns[] = {
      {LEFT, UP}, {RIGHT, DOWN}, {UP, RIGHT}, {DOWN, LEFT}, {UP | LEFT, RIGHT | UP},
   };
   wii_pad_map map;
   wii_pad_map_defaults(&map);
   map.orientation = WII_PAD_SIDEWAYS;
   map.stick[0] = WII_PAD_STICK_DPAD;
   for (unsigned i = 0; i < sizeof(turns) / sizeof(turns[0]); i++) {
      const uint32_t player = turns[i].player;
      const wii_pad_state dpad = {.dpad = player};
      WII_CHECK_U32(apply(&map, &dpad).buttons, turns[i].remote);
      /* A stick used as the D-pad turns with it. */
      const float x = (player & LEFT) != 0 ? -0.7f : ((player & RIGHT) != 0 ? 0.7f : 0.0f);
      const float y = (player & DOWN) != 0 ? -0.7f : ((player & UP) != 0 ? 0.7f : 0.0f);
      wii_pad_memory memory = {0};
      WII_CHECK_U32(push_left(&map, &memory, x, y), turns[i].remote);
   }
}

WII_TEST(pad_map_sideways_leaves_buttons_mapped_to_a_direction)
{
   wii_pad_map map;
   wii_pad_map_defaults(&map);
   map.orientation = WII_PAD_SIDEWAYS;
   map.button[WII_PAD_X] = WII_PAD_TARGET_UP;
   const wii_pad_state pad = {.buttons = 1u << WII_PAD_X};
   WII_CHECK_U32(apply(&map, &pad).buttons, UP);
}

WII_TEST(pad_map_sideways_turns_the_acceleration)
{
   /* Gravity reads +1 g upwards. Each case names the side of the gamepad that
    * is up, and which end of a sideways remote that is. */
   static const struct
   {
      float pad[3];
      int upright[3];
      int sideways[3];
   } cases[] = {
      /* Flat: the buttons are up either way. */
      {{0.0f, 0.0f, 1.0f}, {0, 0, 104}, {0, 0, 104}},
      /* Its left side: the sideways remote's front end. */
      {{1.0f, 0.0f, 0.0f}, {104, 0, 0}, {0, 104, 0}},
      /* Its far side: the sideways remote's right side, so x is negative. */
      {{0.0f, 1.0f, 0.0f}, {0, 104, 0}, {-104, 0, 0}},
      {{0.25f, -0.5f, 0.75f}, {26, -52, 78}, {52, 26, 78}},
      /* The remote saturates at 5 g. */
      {{9.0f, 0.0f, -9.0f}, {520, 0, -520}, {0, 520, -520}},
   };
   wii_pad_map map;
   wii_pad_map_defaults(&map);
   for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      wii_pad_state pad = {0};
      memcpy(pad.accel, cases[i].pad, sizeof(pad.accel));
      map.orientation = WII_PAD_UPRIGHT;
      const wii_pad_remote upright = apply(&map, &pad);
      map.orientation = WII_PAD_SIDEWAYS;
      const wii_pad_remote sideways = apply(&map, &pad);
      for (unsigned axis = 0; axis < 3; axis++) {
         WII_CHECK(upright.accel[axis] == cases[i].upright[axis]);
         WII_CHECK(sideways.accel[axis] == cases[i].sideways[axis]);
      }
   }
}

WII_TEST(pad_map_stick_presses_the_dpad_without_flicker)
{
   wii_pad_map map;
   wii_pad_map_defaults(&map);
   map.stick[0] = WII_PAD_STICK_DPAD;
   wii_pad_memory memory = {0};
   WII_CHECK_U32(push_left(&map, &memory, 0.45f, 0.0f), 0u);
   WII_CHECK_U32(push_left(&map, &memory, 0.55f, 0.0f), RIGHT);
   WII_CHECK_U32(push_left(&map, &memory, 0.45f, 0.0f), RIGHT);
   WII_CHECK_U32(push_left(&map, &memory, 0.55f, 0.0f), RIGHT);
   WII_CHECK_U32(push_left(&map, &memory, 0.35f, 0.0f), 0u);
   WII_CHECK_U32(push_left(&map, &memory, 0.45f, 0.0f), 0u);
   /* Holding one direction does not make the opposite one easier. */
   WII_CHECK_U32(push_left(&map, &memory, 1.0f, 0.0f), RIGHT);
   WII_CHECK_U32(push_left(&map, &memory, -0.45f, 0.0f), 0u);
   WII_CHECK_U32(push_left(&map, &memory, -0.55f, 0.0f), LEFT);
   /* Diagonals, on a round stick. */
   memset(&memory, 0, sizeof(memory));
   WII_CHECK_U32(push_left(&map, &memory, 0.707f, 0.707f), RIGHT | UP);
   WII_CHECK_U32(push_left(&map, &memory, -0.707f, -0.707f), LEFT | DOWN);
}

WII_TEST(pad_map_opposite_directions_cancel_out)
{
   wii_pad_map map;
   wii_pad_map_defaults(&map);
   map.button[WII_PAD_X] = WII_PAD_TARGET_UP;
   const wii_pad_state stick = {.dpad = LEFT | UP, .stick = {{0.0f, 0.0f}, {1.0f, 0.0f}}};
   WII_CHECK_U32(apply(&map, &stick).buttons, UP);
   const wii_pad_state button = {.dpad = DOWN, .buttons = 1u << WII_PAD_X};
   WII_CHECK_U32(apply(&map, &button).buttons, 0u);
}

WII_TEST(pad_map_stick_covers_the_nunchuks_range)
{
   static const struct
   {
      float x;
      float y;
      int stick_x;
      int stick_y;
   } cases[] = {
      {0.0f, 0.0f, 0, 0},
      {0.1f, 0.0f, 0, 0},                /* in the dead zone */
      {0.125f, 0.0f, 1, 0},              /* it starts from 0 */
      {0.56f, 0.0f, 48, 0},              /* half of what is left */
      {1.0f, 0.0f, WII_WPAD_STICK_MAX, 0},
      {-1.0f, 0.0f, -WII_WPAD_STICK_MAX, 0},
      {0.0f, 1.0f, 0, WII_WPAD_STICK_MAX},
      {0.0f, -1.0f, 0, -WII_WPAD_STICK_MAX},
      {1.0f, 1.0f, 68, 68},              /* never past the edge */
      {NAN, 0.0f, 0, 0},
   };
   wii_pad_map map;
   wii_pad_map_defaults(&map);
   for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      const wii_pad_state pad = {.stick = {{cases[i].x, cases[i].y}, {0.0f, 0.0f}}};
      const wii_pad_remote remote = apply(&map, &pad);
      WII_CHECK(remote.nunchuk.stick[0] == cases[i].stick_x);
      WII_CHECK(remote.nunchuk.stick[1] == cases[i].stick_y);
      WII_CHECK_U32(remote.buttons, 0u);
   }
}

WII_TEST(pad_map_two_nunchuk_sticks_use_the_one_pushed_further)
{
   wii_pad_map map;
   wii_pad_map_defaults(&map);
   map.stick[1] = WII_PAD_STICK_NUNCHUK;
   const wii_pad_state right = {.stick = {{0.3f, 0.0f}, {0.0f, -1.0f}}};
   wii_pad_remote remote = apply(&map, &right);
   WII_CHECK(remote.nunchuk.stick[0] == 0);
   WII_CHECK(remote.nunchuk.stick[1] == -WII_WPAD_STICK_MAX);
   const wii_pad_state left = {.stick = {{1.0f, 0.0f}, {0.0f, -0.9f}}};
   remote = apply(&map, &left);
   WII_CHECK(remote.nunchuk.stick[0] == WII_WPAD_STICK_MAX);
   WII_CHECK(remote.nunchuk.stick[1] == 0);
}

WII_TEST(pad_map_plugs_the_nunchuk_in_when_something_uses_it)
{
   const wii_pad_state idle = {0};
   wii_pad_map map;
   wii_pad_map_defaults(&map);
   const wii_pad_remote remote = apply(&map, &idle);
   WII_CHECK(remote.nunchuk_connected);
   WII_CHECK(remote.nunchuk.accel[0] == 0);
   WII_CHECK(remote.nunchuk.accel[1] == 0);
   WII_CHECK(remote.nunchuk.accel[2] == WII_WPAD_NUNCHUK_ACCEL_1G);

   map.stick[0] = WII_PAD_STICK_NONE;
   WII_CHECK(apply(&map, &idle).nunchuk_connected);
   map.button[WII_PAD_L] = WII_PAD_TARGET_NONE;
   WII_CHECK(apply(&map, &idle).nunchuk_connected);
   map.button[WII_PAD_ZL] = WII_PAD_TARGET_NONE;
   WII_CHECK(!apply(&map, &idle).nunchuk_connected);
   map.stick[1] = WII_PAD_STICK_NUNCHUK;
   WII_CHECK(apply(&map, &idle).nunchuk_connected);
}

/* The remote's buttons after one sample, keeping its history. */
static uint32_t
hold(const wii_pad_map *map, wii_pad_memory *memory, uint32_t buttons, uint32_t dpad)
{
   const wii_pad_state pad = {.buttons = buttons, .dpad = dpad};
   wii_pad_remote remote;
   wii_pad_map_apply(map, &pad, memory, &remote);
   return remote.buttons;
}

#define TV (1u << WII_PAD_TV)

WII_TEST(pad_map_tv_alone_is_home_once_let_go)
{
   wii_pad_map map;
   wii_pad_map_defaults(&map);
   wii_pad_memory memory = {0};
   for (unsigned i = 0; i < 30; i++) {
      WII_CHECK_U32(hold(&map, &memory, TV, 0), 0);
   }
   for (unsigned i = 0; i < WII_PAD_HOME_SAMPLES; i++) {
      WII_CHECK_U32(hold(&map, &memory, 0, 0), WII_WPAD_BUTTON_HOME);
   }
   WII_CHECK_U32(hold(&map, &memory, 0, 0), 0);
   /* It works again, and another button does not cut HOME short. */
   WII_CHECK_U32(hold(&map, &memory, TV, 0), 0);
   WII_CHECK_U32(hold(&map, &memory, 0, 0), WII_WPAD_BUTTON_HOME);
   WII_CHECK_U32(hold(&map, &memory, 1u << WII_PAD_A, 0),
                 WII_WPAD_BUTTON_HOME | WII_WPAD_BUTTON_A);
}

WII_TEST(pad_map_tv_with_another_button_belongs_to_the_wii_u)
{
   wii_pad_map map;
   wii_pad_map_defaults(&map);
   /* TV first or last, let go first or last: the program sees nothing. */
   for (unsigned order = 0; order < 4; order++) {
      wii_pad_memory memory = {0};
      if ((order & 1u) != 0) {
         WII_CHECK_U32(hold(&map, &memory, TV, 0), 0);
      }
      WII_CHECK_U32(hold(&map, &memory, TV, LEFT), 0);
      WII_CHECK_U32(hold(&map, &memory, TV, LEFT), 0);
      WII_CHECK_U32((order & 2u) != 0 ? hold(&map, &memory, TV, 0)
                                      : hold(&map, &memory, 0, LEFT), 0);
      for (unsigned i = 0; i < 2 * WII_PAD_HOME_SAMPLES; i++) {
         WII_CHECK_U32(hold(&map, &memory, 0, 0), 0);
      }
      /* The next press is the program's again. */
      WII_CHECK_U32(hold(&map, &memory, 0, LEFT), LEFT);
   }

   /* A button without a use counts as well, and so does the Nunchuk's. */
   wii_pad_memory memory = {0};
   WII_CHECK_U32(hold(&map, &memory, TV | 1u << WII_PAD_LEFT_STICK_CLICK, 0), 0);
   WII_CHECK_U32(hold(&map, &memory, 0, 0), 0);
   const wii_pad_state c = {.buttons = TV | 1u << WII_PAD_L};
   wii_pad_remote remote;
   wii_pad_map_apply(&map, &c, &memory, &remote);
   WII_CHECK_U32(remote.nunchuk.buttons, 0);
   WII_CHECK_U32(hold(&map, &memory, 0, 0), 0);
}

WII_TEST(pad_map_tv_blocks_only_what_was_held_with_it)
{
   wii_pad_map map;
   wii_pad_map_defaults(&map);
   wii_pad_memory memory = {0};
   const uint32_t a = 1u << WII_PAD_A, b = 1u << WII_PAD_B;
   WII_CHECK_U32(hold(&map, &memory, TV | a, 0), 0);
   WII_CHECK_U32(hold(&map, &memory, a, 0), 0);
   WII_CHECK_U32(hold(&map, &memory, a | b, 0), WII_WPAD_BUTTON_B);
   WII_CHECK_U32(hold(&map, &memory, 0, 0), 0);
   WII_CHECK_U32(hold(&map, &memory, a, 0), WII_WPAD_BUTTON_A);
}

WII_TEST(pad_map_tv_as_another_button_acts_at_once)
{
   wii_pad_map map;
   wii_pad_map_defaults(&map);
   map.button[WII_PAD_TV] = WII_PAD_TARGET_1;
   map.button[WII_PAD_X] = WII_PAD_TARGET_HOME;
   wii_pad_memory memory = {0};
   WII_CHECK_U32(hold(&map, &memory, TV, LEFT), WII_WPAD_BUTTON_1 | LEFT);
   WII_CHECK_U32(hold(&map, &memory, 0, 0), 0);
   WII_CHECK_U32(hold(&map, &memory, 1u << WII_PAD_X, UP), WII_WPAD_BUTTON_HOME | UP);
}

WII_TEST(pad_command_acts_once_and_hides_its_buttons)
{
   const uint32_t zl = 1u << WII_PAD_ZL, zr = 1u << WII_PAD_ZR, minus = 1u << WII_PAD_MINUS;
   const uint32_t a = 1u << WII_PAD_A;
   bool held = false;
   uint32_t buttons = zl | zr | a;
   WII_CHECK(!wii_pad_command(&held, &buttons));
   WII_CHECK_U32(buttons, zl | zr | a); /* the program's, until it is complete */
   buttons = zl | zr | minus | a;
   WII_CHECK(wii_pad_command(&held, &buttons));
   WII_CHECK_U32(buttons, a);
   buttons = zl | zr | minus;
   WII_CHECK(!wii_pad_command(&held, &buttons));
   WII_CHECK_U32(buttons, 0u);
   /* Letting go one after the other presses nothing. */
   buttons = zl;
   WII_CHECK(!wii_pad_command(&held, &buttons));
   WII_CHECK_U32(buttons, 0u);
   buttons = 0u;
   WII_CHECK(!wii_pad_command(&held, &buttons));
   buttons = zl;
   WII_CHECK(!wii_pad_command(&held, &buttons));
   WII_CHECK_U32(buttons, zl);
   buttons = zl | zr | minus;
   WII_CHECK(wii_pad_command(&held, &buttons));
}
