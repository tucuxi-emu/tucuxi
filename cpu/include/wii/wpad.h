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

/** @brief Accelerometer units for 1 g; the values are relative to 0 g. It is
 *         the calibration the virtual remote reports (wii_bt_remote). */
#define WII_WPAD_ACCEL_1G 104

/** @brief A Nunchuk's accelerometer units for 1 g, relative to 0 g; the
 *         calibration the virtual Nunchuk reports. */
#define WII_WPAD_NUNCHUK_ACCEL_1G 204
/** @brief A Nunchuk stick pushed fully along one axis, relative to its
 *         centre; the calibration the virtual Nunchuk reports. */
#define WII_WPAD_STICK_MAX 96

/** @brief A Nunchuk's state. */
typedef struct wii_wpad_nunchuk
{
   uint32_t buttons;  /**< WII_WPAD_EXT_BUTTON_Z and _C. */
   int8_t stick[2];   /**< x to the right, y up; see ::WII_WPAD_STICK_MAX. */
   int16_t accel[3];  /**< In the remote's axes; at rest (0, 0, 1 g). */
} wii_wpad_nunchuk;

/** @brief Infrared dots a Wii Remote's camera tracks. */
#define WII_WPAD_IR_DOTS 4
/** @brief Width and height of the camera's coordinates. */
#define WII_WPAD_IR_WIDTH 1024
#define WII_WPAD_IR_HEIGHT 768

/** @brief One infrared dot, in the camera's own coordinates: x falls as the
 *         remote turns right and y grows as it turns down. */
typedef struct wii_wpad_ir_dot
{
   bool visible;
   uint16_t x;    /**< 0 to 1023. */
   uint16_t y;    /**< 0 to 767. */
   uint8_t size;  /**< 0 to 15. */
} wii_wpad_ir_dot;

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
   /** Accelerometer in ::WII_WPAD_ACCEL_1G units, 0 at 0 g. */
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
   wii_wpad_ir_dot dots[WII_WPAD_IR_DOTS];
   wii_wpad_extension extension;
   uint32_t extension_buttons;
   int8_t stick[2];
   int16_t extension_accel[3];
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
 * slot resets edge detection so the first poll has no spurious button-up bits,
 * and puts the remote at rest: lying flat, buttons up, seeing no infrared dot.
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
 * @brief Update the accelerometer values for a slot.
 *
 * In the Wii Remote's axes and ::WII_WPAD_ACCEL_1G units, relative to 0 g. A
 * remote lying flat with its buttons up reads (0, 0, WII_WPAD_ACCEL_1G).
 *
 * @return true on success, false for an invalid slot or a disconnected slot.
 */
bool
wii_wpad_set_accel(wii_wpad *wpad, unsigned slot,
                   int16_t x, int16_t y, int16_t z);

/**
 * @brief Update the IR pointer for a slot: one dot, the others not visible.
 *
 * @param valid True if the pointer is visible.
 * @return true on success, false for an invalid slot or a disconnected slot.
 */
bool
wii_wpad_set_ir(wii_wpad *wpad, unsigned slot, bool valid,
                int16_t x, int16_t y);

/**
 * @brief Update every infrared dot the remote's camera sees.
 *
 * Dots outside the camera's range count as not visible. The slot's `ir`
 * becomes the first visible one.
 *
 * @return true on success, false for an invalid slot, a disconnected slot or
 *         NULL dots.
 */
bool
wii_wpad_set_ir_dots(wii_wpad *wpad, unsigned slot,
                     const wii_wpad_ir_dot dots[WII_WPAD_IR_DOTS]);

/**
 * @brief Point the remote at a place on the screen.
 *
 * For a pointer that does not come from a camera, such as a touchscreen:
 * places the two ends of a sensor bar where the camera would see them, for a
 * 4:3 screen with the bar above it (the default SYSCONF). Uses
 * the slot's accelerometer values for the remote's roll, as a guest does when
 * it works the pointer out, so set those first.
 *
 * @param visible false when the remote points away from the screen.
 * @param x       0.0 (left edge) to 1.0 (right edge).
 * @param y       0.0 (top edge) to 1.0 (bottom edge).
 *
 * @return true on success, false for an invalid slot or a disconnected slot.
 */
bool
wii_wpad_set_pointer(wii_wpad *wpad, unsigned slot, bool visible, float x, float y);

/**
 * @brief Set the attached extension and its held buttons.
 *
 * A newly attached one starts at rest: stick centred, lying flat.
 *
 * @return true on success, false for an invalid slot, a disconnected slot or
 *         an invalid extension value.
 */
bool
wii_wpad_set_extension(wii_wpad *wpad, unsigned slot,
                       wii_wpad_extension extension, uint32_t buttons);

/**
 * @brief Plug a Nunchuk into a slot, if none is, and set its state.
 *
 * wii_wpad_set_extension() with ::WII_WPAD_EXT_NONE unplugs it.
 *
 * @return true on success, false for an invalid slot, a disconnected slot or
 *         NULL state.
 */
bool
wii_wpad_set_nunchuk(wii_wpad *wpad, unsigned slot, const wii_wpad_nunchuk *nunchuk);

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

#ifdef __cplusplus
}
#endif

/** @} */
