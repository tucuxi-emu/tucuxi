/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file build.h
 * @brief Which of the two builds this is: the release, or the one being worked on.
 *
 * The development build (CMake option TUCUXI_DEV, tools/dev-build.sh) is
 * installed beside a release, so that a fault can be checked in both. It has
 * bundles of its own, and does not touch the files a release writes for
 * itself: hand-off, reports, shader store and test program. The apps, the
 * Wii's SD card and NAND, and the settings are the same for both.
 */
#pragma once

#ifdef TUCUXI_DEV
/** @brief The name in the menu's title. */
#define VM_BUILD_TITLE "Tucuxi Dev"
/** @brief In the names of the files that belong to one build. */
#define VM_BUILD_SUFFIX "_dev"
#else
#define VM_BUILD_TITLE "Tucuxi"
#define VM_BUILD_SUFFIX ""
#endif

/**
 * @brief The version, shown in the menu: "0.5.0" for a release,
 *        "nightly-<hash>" for a nightly build (tools/nightly.sh), the commit
 *        for tools/dev-build.sh.
 *
 * A program's CMakeLists.txt passes it on (CMake variable TUCUXI_VERSION).
 */
#ifdef TUCUXI_VERSION
#define VM_BUILD_VERSION TUCUXI_VERSION
#else
#define VM_BUILD_VERSION "local build"
#endif
