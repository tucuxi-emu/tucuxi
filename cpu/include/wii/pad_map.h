/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file pad_map.h
 * @brief Turn a two-stick gamepad into a Wii Remote with a Nunchuk.
 *
 * @defgroup wii_pad_map Gamepad mapping
 * @{
 *
 * The Wii U GamePad stands in for a Wii Remote (ADR 0014). Which of its
 * buttons and sticks press what is a ::wii_pad_map, which the configuration
 * file can change (wii/config.h, ADR 0017). This module knows nothing about
 * the Wii U, so the host tests cover it.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "wii/wpad.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief The gamepad's buttons that can be mapped. */
typedef enum wii_pad_button
{
   WII_PAD_A = 0,
   WII_PAD_B,
   WII_PAD_X,
   WII_PAD_Y,
   WII_PAD_L,
   WII_PAD_R,
   WII_PAD_ZL,
   WII_PAD_ZR,
   WII_PAD_PLUS,
   WII_PAD_MINUS,
   WII_PAD_TV,
   WII_PAD_LEFT_STICK_CLICK,
   WII_PAD_RIGHT_STICK_CLICK,
   WII_PAD_BUTTON_COUNT
} wii_pad_button;

/** @brief What a gamepad button presses. */
typedef enum wii_pad_target
{
   WII_PAD_TARGET_NONE = 0,
   WII_PAD_TARGET_A,
   WII_PAD_TARGET_B,
   WII_PAD_TARGET_1,
   WII_PAD_TARGET_2,
   WII_PAD_TARGET_PLUS,
   WII_PAD_TARGET_MINUS,
   WII_PAD_TARGET_HOME,
   /* The remote's own directions, whichever way it is held. */
   WII_PAD_TARGET_UP,
   WII_PAD_TARGET_DOWN,
   WII_PAD_TARGET_LEFT,
   WII_PAD_TARGET_RIGHT,
   WII_PAD_TARGET_NUNCHUK_C,
   WII_PAD_TARGET_NUNCHUK_Z,
   WII_PAD_TARGET_COUNT
} wii_pad_target;

/** @brief What a stick moves. */
typedef enum wii_pad_stick_use
{
   WII_PAD_STICK_NONE = 0,
   WII_PAD_STICK_NUNCHUK,
   WII_PAD_STICK_DPAD,
   WII_PAD_STICK_USE_COUNT
} wii_pad_stick_use;

/** @brief How the emulated remote is held. */
typedef enum wii_pad_orientation
{
   /** Pointing away from the player. */
   WII_PAD_UPRIGHT = 0,
   /** Like a NES controller: its front end points to the player's left. */
   WII_PAD_SIDEWAYS,
   WII_PAD_ORIENTATION_COUNT
} wii_pad_orientation;

/** @brief The settings of one gamepad. */
typedef struct wii_pad_map
{
   wii_pad_orientation orientation;             /**< Turns the D-pad and tilt. */
   wii_pad_stick_use stick[2];                  /**< Left, right. */
   wii_pad_target button[WII_PAD_BUTTON_COUNT]; /**< By ::wii_pad_button. */
} wii_pad_map;

/** @brief One sample of the gamepad, as the player sees it. */
typedef struct wii_pad_state
{
   uint32_t buttons;   /**< 1 << ::wii_pad_button for each one held. */
   uint32_t dpad;      /**< WII_WPAD_BUTTON_LEFT, _RIGHT, _UP and _DOWN. */
   float stick[2][2];  /**< Left, right; x to the right, y up, -1 to 1. */
   float accel[3];     /**< In g, in the axes of an upright remote lying on
                            the gamepad: x left, y away from the player, z up. */
} wii_pad_state;

/** @brief Samples HOME lasts after TV: about as long as a tap, at 60 a second. */
#define WII_PAD_HOME_SAMPLES 8u

/** @brief What a sample needs to know about those before it. */
typedef struct wii_pad_memory
{
   uint32_t held[2];         /**< Directions each stick holds on the D-pad. */
   bool tv_alone;            /**< TV is held, and nothing else was with it. */
   bool tv_combination;      /**< TV is held, and something else was with it. */
   unsigned home;            /**< Samples HOME still lasts. */
   uint32_t blocked_buttons; /**< Held with TV, and not let go since. */
   uint32_t blocked_dpad;
} wii_pad_memory;

/** @brief The Wii Remote's state, in the units of wii/wpad.h. */
typedef struct wii_pad_remote
{
   uint32_t buttons;          /**< WII_WPAD_BUTTON_*. */
   int16_t accel[3];
   bool nunchuk_connected;
   wii_wpad_nunchuk nunchuk;  /**< At rest when not connected. */
} wii_pad_remote;

/**
 * @brief Set the default mapping.
 *
 * An upright remote; A and R press A, B and ZR press B, X is 1, Y is 2, + and
 * - are themselves, TV is HOME, L is the Nunchuk's C and ZL its Z. The left
 * stick is the Nunchuk's, the right one the D-pad.
 *
 * @param[out] map Mapping to set.
 */
void
wii_pad_map_defaults(wii_pad_map *map);

/**
 * @brief Whether a mapping uses the Nunchuk, with a stick or with a button.
 *
 * @param map Mapping to examine.
 * @return true if the remote has a Nunchuk plugged in.
 */
bool
wii_pad_map_has_nunchuk(const wii_pad_map *map);

/**
 * @brief Work out the Wii Remote's state from one sample of the gamepad.
 *
 * - The D-pad and a stick used as one are turned with the orientation, and so
 *   is the acceleration. A button mapped to a direction is not.
 * - Opposite directions held together cancel out: a D-pad cannot send both.
 * - A stick used as the D-pad presses a direction past half way and lets go a
 *   little closer to the centre, so it does not flicker.
 * - With both sticks on the Nunchuk, the one pushed further counts.
 * - TV as HOME acts when it is let go, for ::WII_PAD_HOME_SAMPLES samples.
 *   Held with another button or the D-pad it is a combination for the Wii U
 *   (Aroma's screenshot plugin uses TV and left): the program sees neither
 *   HOME nor what was held with it, until that is let go. TV as anything else
 *   acts at once.
 * - The Nunchuk's accelerometer stays at rest: the gamepad has one, and it is
 *   the remote's.
 *
 * @param map            The mapping.
 * @param pad            The sample.
 * @param[in,out] memory Zeroed before the first sample, then kept.
 * @param[out] remote    Receives the remote's state.
 */
void
wii_pad_map_apply(const wii_pad_map *map, const wii_pad_state *pad,
                  wii_pad_memory *memory, wii_pad_remote *remote);

/**
 * @brief Watch for ZL, ZR and - held together: a command to Tucuxi itself.
 *
 * Once they are, the program sees none of the three until all are let go.
 *
 * @param[in,out] held    False before the first sample, then kept.
 * @param[in,out] buttons Bits of ::wii_pad_button; loses those of the command.
 * @return true at the sample that completes it, once.
 */
bool
wii_pad_command(bool *held, uint32_t *buttons);

#ifdef __cplusplus
}
#endif

/** @} */
