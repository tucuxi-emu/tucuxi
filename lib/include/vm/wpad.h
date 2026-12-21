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
#include <stdint.h>

#include "wii/wpad.h"

#ifdef __cplusplus
extern "C" {
#endif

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
 * @brief Hand the GamePad's held buttons to the guest's Wii Remote.
 *
 * Call from the thread that reads the GamePad (VPADRead), once per new
 * sample. The next vm_wpad_poll() on the guest thread puts the buttons in
 * slot 0, unless a real Wii Remote is connected on WPAD channel 0. Only
 * buttons are carried; motion and the pointer stay at rest.
 *
 * Mapping, for a remote held upright: D-pad to D-pad, A to A, B to B,
 * X to 1, Y to 2, + to +, - to -, TV to HOME. The GamePad's own HOME is
 * left out: the Wii U system takes it for its HOME Menu. The host must turn
 * the system's TV menu off for TV to be free (VPADSetTVMenuInvalid).
 *
 * @param present   false when the GamePad is not connected; slot 0 is then
 *                  disconnected unless a real remote holds it.
 * @param vpad_hold VPADStatus::hold from the latest sample.
 */
void
vm_wpad_set_gamepad(bool present, uint32_t vpad_hold);

/** @brief Stop the WPAD service. Safe to call more than once. */
void
vm_wpad_shutdown(void);

#ifdef __cplusplus
}
#endif
