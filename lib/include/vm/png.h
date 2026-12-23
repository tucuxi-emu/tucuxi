/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file png.h
 * @brief Read a small picture, such as an app's icon, from an untrusted PNG.
 *
 * Decoding is libpng's; this adds the limits and the fitting. Portable.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Largest PNG file accepted. A Homebrew Channel icon is a few KiB. */
#define VM_PNG_MAX_FILE (512u * 1024u)
/** @brief Largest width or height accepted; bounds the memory to 4 MiB. */
#define VM_PNG_MAX_SIDE 1024u

/**
 * @brief Decode a PNG into a box of RGBA pixels.
 *
 * A picture larger than the box is scaled down to fit; a smaller one keeps
 * its size. Either is centred, with clear pixels around it.
 *
 * @param data    The PNG file.
 * @param size    Its bytes.
 * @param width   Width of the box.
 * @param height  Height of the box.
 * @param rgba    Receives @p width * @p height * 4 bytes, alpha not
 *                premultiplied. Unchanged on failure.
 *
 * @return false if it is not a whole, valid PNG within the limits above, or
 *         memory ran out.
 */
bool
vm_png_fit(const void *data, size_t size, uint32_t width, uint32_t height, uint8_t *rgba);

#ifdef __cplusplus
}
#endif
