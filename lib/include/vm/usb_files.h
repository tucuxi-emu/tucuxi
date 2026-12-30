/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file usb_files.h
 * @brief A USB drive's files under `usb:/`, for reading only.
 *
 * Wii U mode mounts only drives it formatted itself. This opens a FAT32 or
 * exFAT drive's sectors (vm/raw_device.h) and makes its files available to
 * fopen(), stat() and opendir(). Nothing on the drive is ever changed.
 */
#pragma once

#include <stdbool.h>

#include "wii/drive.h"

/** @brief What paths on the drive start with. */
#define VM_USB_PREFIX "usb:"

/** @brief What came of vm_usb_files_mount(). */
typedef enum vm_usb_result
{
   VM_USB_OK = 0,
   VM_USB_NO_DRIVE,  /**< Nothing plugged in, or not allowed. */
   VM_USB_WII_U,     /**< Only drives without partitions: blank, or the Wii U's. */
   VM_USB_FORMAT     /**< A format that cannot be read; see `format`. */
} vm_usb_result;

/**
 * @brief Mount the first drive with a FAT32 or exFAT partition.
 *
 * A drive mounted before is let go first: close its files. Of two drives, one
 * may be the Wii U's own; it is passed over.
 *
 * @param[out] format What the drive is formatted as; may be NULL.
 */
vm_usb_result
vm_usb_files_mount(wii_drive_format *format);

/** @brief Let the drive go; do this before the program ends. */
void
vm_usb_files_unmount(void);

/** @brief Whether a path is on the USB drive. */
bool
vm_usb_files_has(const char *path);
