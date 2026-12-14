/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file file.h
 * @brief Whole-file reads for a Wii U VM host (DOLs, shaders, ...).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/**
 * @brief Read a whole file into a new heap buffer.
 *
 * @param path       Host path, e.g. under WHBGetSdCardMountPath() or /vol/content.
 * @param[out] size  Receives the length in bytes on success.
 *
 * @return The contents, to be released with free(), or NULL if the file is
 *         missing, empty, unreadable or does not fit in memory.
 */
uint8_t *
vm_read_file(const char *path, size_t *size);
