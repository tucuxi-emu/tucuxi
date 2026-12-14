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

/** @brief Stop the WPAD service. Safe to call more than once. */
void
vm_wpad_shutdown(void);

#ifdef __cplusplus
}
#endif
