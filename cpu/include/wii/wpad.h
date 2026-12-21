/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file wpad.h
 * @brief Host-side Wii Remote input model.
 *
 * @defgroup wii_wpad WPAD input
 * @{
 *
 * WPAD is the Wii Remote and extension-controller interface. This module owns
 * the platform-neutral input state; a host or Wii U backend feeds it from a
 * real controller. Guest-facing transport is deliberately separate so the
 * model can be tested without a Bluetooth stack.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Number of Wii Remote slots understood by the model. */
#define WII_WPAD_MAX_SLOTS 4

/**
 * @brief Canonical Wii Remote button bits, in the Wii U/RVL SDK WPAD layout
 *        (padscore's WPAD_BUTTON_*). libogc's mask and the remote's HID
 *        reports put the two bytes the other way round; wii_bt_remote
 *        converts when it builds a report.
 */
#define WII_WPAD_BUTTON_LEFT  0x0001u
#define WII_WPAD_BUTTON_RIGHT 0x0002u
#define WII_WPAD_BUTTON_DOWN  0x0004u
#define WII_WPAD_BUTTON_UP    0x0008u
#define WII_WPAD_BUTTON_PLUS  0x0010u
#define WII_WPAD_BUTTON_2     0x0100u
#define WII_WPAD_BUTTON_1     0x0200u
#define WII_WPAD_BUTTON_B     0x0400u
#define WII_WPAD_BUTTON_A     0x0800u
#define WII_WPAD_BUTTON_MINUS 0x1000u
#define WII_WPAD_BUTTON_HOME  0x8000u

/** @brief Nunchuk/Classic extension button bits. */
#define WII_WPAD_EXT_BUTTON_Z 0x0001u
#define WII_WPAD_EXT_BUTTON_C 0x0002u

/** @brief Controller extension attached to a slot. */
typedef enum wii_wpad_extension
{
   WII_WPAD_EXT_NONE = 0,
   WII_WPAD_EXT_NUNCHUK,
   WII_WPAD_EXT_CLASSIC
} wii_wpad_extension;

/** @brief One snapshot of a slot, including edge-detected buttons. */
typedef struct wii_wpad_report
{
   /** Whether a remote is connected in this slot. */
   bool connected;
   /** Buttons held in this poll. */
   uint32_t buttons;
   /** Buttons that changed from released to held since the previous poll. */
   uint32_t buttons_down;
   /** Buttons that changed from held to released since the previous poll. */
   uint32_t buttons_up;
   /** Raw accelerometer values, as reported by the remote. */
   int16_t accel[3];
   /** True when the IR fields below contain a valid pointer. */
   bool ir_valid;
   /** IR pointer coordinates. */
   int16_t ir[2];
   /** Extension type. */
   wii_wpad_extension extension;
   /** Extension buttons held. */
   uint32_t extension_buttons;
   /** Battery level in percent, or -1 when unknown. */
   int8_t battery;
   /** Monotonic sequence incremented whenever the slot state changes. */
   uint32_t sequence;
} wii_wpad_report;

/** @brief One controller slot. */
typedef struct wii_wpad_slot
{
   bool connected;
   uint32_t buttons;
   uint32_t last_buttons;
   int16_t accel[3];
   bool ir_valid;
   int16_t ir[2];
   wii_wpad_extension extension;
   uint32_t extension_buttons;
   int8_t battery;
   uint32_t sequence;
} wii_wpad_slot;

/** @brief Four-slot WPAD input model. */
typedef struct wii_wpad
{
   wii_wpad_slot slots[WII_WPAD_MAX_SLOTS];
} wii_wpad;

/**
 * @brief Initialise all slots as disconnected.
 *
 * @param wpad Model to initialise; must not be NULL.
 */
void
wii_wpad_init(wii_wpad *wpad);

/**
 * @brief Set a slot's connection state.
 *
 * Disconnecting clears the transient button and extension state. Connecting a
 * slot resets edge detection so the first poll has no spurious button-up bits.
 *
 * @return true on success, false for an invalid slot.
 */
bool
wii_wpad_set_connected(wii_wpad *wpad, unsigned slot, bool connected);

/**
 * @brief Replace the held button mask for a slot.
 *
 * @return true on success, false for an invalid slot or a disconnected slot.
 */
bool
wii_wpad_set_buttons(wii_wpad *wpad, unsigned slot, uint32_t buttons);

/**
 * @brief Update the raw accelerometer values for a slot.
 *
 * @return true on success, false for an invalid slot or a disconnected slot.
 */
bool
wii_wpad_set_accel(wii_wpad *wpad, unsigned slot,
                   int16_t x, int16_t y, int16_t z);

/**
 * @brief Update the IR pointer for a slot.
 *
 * @param valid True if the pointer is visible.
 * @return true on success, false for an invalid slot or a disconnected slot.
 */
bool
wii_wpad_set_ir(wii_wpad *wpad, unsigned slot, bool valid,
                int16_t x, int16_t y);

/**
 * @brief Set the attached extension and its held buttons.
 *
 * @return true on success, false for an invalid slot, a disconnected slot or
 *         an invalid extension value.
 */
bool
wii_wpad_set_extension(wii_wpad *wpad, unsigned slot,
                       wii_wpad_extension extension, uint32_t buttons);

/**
 * @brief Set the reported battery percentage.
 *
 * @return true on success, false for an invalid slot or a disconnected slot.
 */
bool
wii_wpad_set_battery(wii_wpad *wpad, unsigned slot, int8_t percent);

/**
 * @brief Read one slot and consume button edges.
 *
 * The first read after a connection reports no button-down/up edges. Every
 * subsequent read clears the edge bits; held state and sensor data remain.
 *
 * @param wpad   Input model.
 * @param slot   Slot index.
 * @param report Destination snapshot.
 *
 * @return true on success, false for invalid arguments or an invalid slot.
 */
bool
wii_wpad_read(wii_wpad *wpad, unsigned slot, wii_wpad_report *report);

/** @brief Most presses a button schedule holds. */
#define WII_WPAD_SCHEDULE_MAX 32

/** @brief Button masks to apply at given instruction counts (a diagnostic). */
typedef struct wii_wpad_schedule
{
   unsigned count;
   /** Next entry to apply. */
   unsigned next;
   struct
   {
      uint32_t buttons;
      uint64_t at;
   } entry[WII_WPAD_SCHEDULE_MAX];
} wii_wpad_schedule;

/**
 * @brief Parse "<hexmask>@<instructions>[,<hexmask>@<instructions>...]".
 *
 * Entries must be in ascending instruction order. Masks are hex, counts
 * decimal.
 *
 * @return true when the whole text is a valid schedule.
 */
bool
wii_wpad_schedule_parse(wii_wpad_schedule *schedule, const char *text);

/**
 * @brief Apply every entry that is due at an instruction count to a slot.
 *
 * @return true when a button mask was applied.
 */
bool
wii_wpad_schedule_apply(wii_wpad_schedule *schedule, wii_wpad *wpad,
                        unsigned slot, uint64_t instructions);

/** @brief A press shorter than this is a tap: the guest's HOME. */
#define WII_HOME_HOLD_MS 1500u
/** @brief How long a tap holds the guest's HOME down. */
#define WII_HOME_PULSE_MS 100u

/**
 * @brief A host HOME button (the GamePad's) shared between the guest and
 *        the host.
 *
 * A tap is the Wii Remote's HOME for the guest, delivered when the button
 * comes up (only then is it known not to be a hold). Holding the button
 * for WII_HOME_HOLD_MS is for the host: it stops the guest. Zero-initialise.
 */
typedef struct wii_home_button
{
   /** The host button is down. */
   bool down;
   /** This press has already passed the hold time. */
   bool held;
   /** When this press began, in milliseconds. */
   uint64_t pressed_at;
   /** The guest's HOME is down until this time, in milliseconds. */
   uint64_t pulse_until;
} wii_home_button;

/**
 * @brief Feed one sample of the host button.
 *
 * @param home       State, zero-initialised once.
 * @param down       Whether the host button is down in this sample.
 * @param now_ms     A monotonic time in milliseconds.
 * @param[out] guest_home Whether the guest's HOME is down now (may be NULL).
 *
 * @return true once per press, the moment it has been held for
 *         WII_HOME_HOLD_MS: the host should stop the guest.
 */
bool
wii_home_button_update(wii_home_button *home, bool down, uint64_t now_ms, bool *guest_home);

#ifdef __cplusplus
}
#endif

/** @} */
