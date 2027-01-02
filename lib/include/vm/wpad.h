/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file wpad.h
 * @brief padscore backend for the guest's Wii Remote model.
 *
 * Reads the Wii Remotes connected to the Wii U through padscore (WPAD) and
 * feeds them into the neutral wii_wpad model that vIOS serves to the guest
 * (ADR 0003). The service is process-wide, so there is one backend per
 * program.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <vpad/input.h>

#include "wii/pad_map.h"
#include "wii/wpad.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A rectangle on a screen, in its pixels. */
typedef struct vm_rect
{
   float x;
   float y;
   float width;
   float height;
} vm_rect;

/**
 * @brief Start the Wii U WPAD service. Safe when no remote is present.
 *
 * @param wpad Model to feed; NULL does nothing.
 */
void
vm_wpad_init(wii_wpad *wpad);

/**
 * @brief Refresh the model from every WPAD channel.
 *
 * @param wpad Model to update; ignored before vm_wpad_init().
 */
void
vm_wpad_poll(wii_wpad *wpad);

/**
 * @brief Choose what the GamePad's buttons and sticks do (ADR 0017).
 *
 * vm_wpad_init() sets the defaults (wii_pad_map_defaults()), so call this
 * after it, from the thread that calls vm_wpad_set_gamepad(). Real Wii Remotes
 * are not affected.
 *
 * @param map Mapping to use from the next sample on; copied.
 */
void
vm_wpad_set_gamepad_map(const wii_pad_map *map);

/**
 * @brief Watch the GamePad for ZL, ZR and - held together (wii_pad_command()).
 *
 * Off at first. From the thread that calls vm_wpad_set_gamepad().
 */
void
vm_wpad_watch_command(bool on);

/** @brief Whether the command was given since the last call. The same thread. */
bool
vm_wpad_take_command(void);

/**
 * @brief Hand the GamePad's state to the guest's Wii Remote (ADR 0014).
 *
 * Call from the thread that reads the GamePad (VPADRead), once per new
 * sample. The next vm_wpad_poll() on the guest thread puts it in slot 0,
 * unless a real Wii Remote is connected on WPAD channel 0; that one only gets
 * the GamePad's HOME, since its own opens the Wii U's HOME Menu.
 *
 * - Buttons, D-pad and sticks, for the remote and its Nunchuk: as
 *   vm_wpad_set_gamepad_map() says. The GamePad's own HOME is left out: the
 *   Wii U system takes it for its HOME Menu. The host must turn the system's
 *   TV menu off for TV to be free (VPADSetTVMenuInvalid). TV as HOME acts when
 *   it is let go, and not at all with another button: see wii/pad_map.h.
 * - Acceleration: the GamePad's, as if the remote lay on its screen, pointing
 *   away from the player, or to the left when the map holds it sideways.
 * - Pointer: touching the picture points the remote there, and it stays when
 *   the finger lifts. Touching beside the picture points it away.
 *
 * @param status  The latest sample, or NULL when the GamePad is not connected;
 *                slot 0 is then disconnected unless a real remote holds it.
 * @param picture Where the guest's screen is on the GamePad, in its 854x480
 *                pixels (vm_display_gamepad_picture()); NULL ignores touches.
 */
void
vm_wpad_set_gamepad(const VPADStatus *status, const vm_rect *picture);

/**
 * @brief Describe the real Wii Remotes seen since vm_wpad_init(), one line
 *        each, for a report. Empty when the GamePad was the only controller.
 *
 * @param text Receives the zero-terminated lines.
 * @param size Size of @p text in bytes.
 */
void
vm_wpad_report(char *text, size_t size);

/** @brief Stop the WPAD service. Safe to call more than once. */
void
vm_wpad_shutdown(void);

#ifdef __cplusplus
}
#endif
