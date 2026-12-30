/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file raw_device.h
 * @brief Read the sectors of a drive: `/dev/usb01`, `/dev/sdcard01`.
 *
 * Aroma's Mocha lets a program's file system client make raw requests. There is
 * no function to write here, on purpose: a drive may hold the user's Wii U games.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <coreinit/filesystem_fsa.h>

/** @brief An open drive. Used by one thread at a time. */
typedef struct vm_raw_device
{
   FSAClientHandle client;
   int32_t handle;
   uint32_t sector_size; /**< 512 if the system does not say. */
   uint64_t sectors;     /**< 0 if the system does not say. */
   int32_t error;        /**< Of the last request that failed (an FSError). */
   void *request;        /**< Memory the requests are made in. */
} vm_raw_device;

/** @brief Open one. @return false if it is not there or not allowed; `error`
 *         has the reason, and there is nothing to close. */
bool
vm_raw_device_open(vm_raw_device *device, const char *path);

/** @brief Close it. */
void
vm_raw_device_close(vm_raw_device *device);

/** @brief Read `count` sectors. `data` must be aligned to 0x40. */
bool
vm_raw_device_read(vm_raw_device *device, uint64_t sector, uint32_t count, void *data);
