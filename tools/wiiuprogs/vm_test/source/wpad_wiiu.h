/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "wii/wpad.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Initialise the Wii U WPAD service. Safe to call when no remote is present. */
void
wpad_wiiu_init(wii_wpad *wpad);

/** Refresh the neutral WPAD model from the Wii U WPAD service. */
void
wpad_wiiu_poll(wii_wpad *wpad);

/** Shut down the Wii U WPAD service. */
void
wpad_wiiu_shutdown(void);

#ifdef __cplusplus
}
#endif
