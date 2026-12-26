/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file launch.h
 * @brief Hand a program from the launcher to the VM host (ADR 0013).
 *
 * The launcher is a menu: it writes a launch request (wii/homebrew.h) to
 * VM_LAUNCH_FILE on the SD card and starts the VM host bundle through
 * Aroma's RPX loader. The VM host takes the request at boot, runs the
 * program with its argv, and starts the request's return bundle (the
 * launcher) when the guest exits. Each run is then a fresh process.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "vm/build.h"
#include "wii/homebrew.h"

/** @brief The request, relative to the SD card's mount path. */
#define VM_LAUNCH_FILE "/wiiu/vm/launch" VM_BUILD_SUFFIX ".txt"
/** @brief The VM host bundle, as the RPX loader takes it (SD-relative). */
#define VM_LAUNCH_VM_BUNDLE "wiiu/apps/vm_test" VM_BUILD_SUFFIX ".wuhb"
/** @brief The launcher bundle, the usual return. */
#define VM_LAUNCH_MENU_BUNDLE "wiiu/apps/launcher" VM_BUILD_SUFFIX ".wuhb"

/**
 * @brief Write @p request to VM_LAUNCH_FILE (the SD card must be mounted).
 * @return false if it could not be written whole.
 */
bool
vm_launch_write(const wii_launch_request *request);

/**
 * @brief Take the request the launcher left, if there is one.
 *
 * The file is removed whether or not it parses, so a program that crashes
 * the VM host is not started again on its next start.
 *
 * @return true if @p request now holds a request.
 */
bool
vm_launch_take(wii_launch_request *request);

/**
 * @brief Start an SD bundle (e.g. VM_LAUNCH_VM_BUNDLE) through Aroma's RPX
 *        loader, as the SYSLaunch* calls do: ProcUI then asks this app to
 *        exit, so keep running its loop.
 * @param bundle      SD-relative path of the .wuhb or .rpx.
 * @param error       Receives a reason on failure (may be NULL).
 * @param error_size  Size of @p error.
 * @return false if the RPX loader module is missing or refused.
 */
bool
vm_launch_bundle(const char *bundle, char *error, size_t error_size);
