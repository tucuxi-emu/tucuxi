/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file console_keys.h
 * @brief The console's own keys, to install channels with.
 *
 * They are read when they are needed, and only then. Nothing here shows, logs
 * or saves them, and the caller wipes them (ADR 0020).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "wii/wad.h"

/**
 * @brief Read the console's OTP through Aroma's Mocha, or else the user's own
 *        dump of it.
 *
 * @param otp   Receives it. Must be aligned to 0x40. Wipe it with wii_wipe().
 * @param dump  The dump's path.
 * @return false if there is neither; @p otp is then wiped.
 */
bool
console_keys_read(uint8_t otp[WII_OTP_SIZE], const char *dump);
