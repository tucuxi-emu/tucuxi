/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file di.h
 * @brief The disc interface (`/dev/di`), backed by a host disc image.
 *
 * @defgroup wii_di Disc interface
 * @{
 *
 * IOS's DI module serves the DVD drive through `/dev/di`. This module opens a
 * raw disc image (an ISO or GCM dump, sectors in order, no container) and
 * answers the commands needed to identify the disc and read its unencrypted
 * area. The image is read as stored: encrypted partition data comes back as
 * ciphertext, because partition opening, ticket handling and AES are not
 * modelled yet.
 *
 * Command blocks and result codes follow Dolphin's `Core/IOS/DI/DI.cpp` and
 * the WiiBrew `/dev/di` documentation, which describe the retail IOS ABI. An
 * ioctl transfers a 0x20-byte command block in; the command's parameters sit
 * in that block, and a result code (::wii_di_result) is the ioctl return
 * value. Positions in command blocks are in 32-bit words, so the byte offset
 * of a read is `position * 4`.
 *
 * Commands that only move the drive or report its state (Seek, Reset, cover
 * status, RequestError) succeed without touching the image, so software that
 * probes the drive works with any image attached.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief DVD sector size: the granularity of disc reads. */
#define WII_DI_SECTOR_SIZE 0x800u
/** @brief Size of the disc ID block at byte 0. */
#define WII_DI_DISK_ID_SIZE 0x20u
/** @brief Command block size of every `/dev/di` ioctl. */
#define WII_DI_COMMAND_SIZE 0x20u
/** @brief Big-endian magic at byte 0x18 of a Wii disc ("Wii magic word"). */
#define WII_DI_WII_MAGIC 0x5D1C9EA3u
/** @brief End of the unencrypted system area, in bytes (words 0-0x14000). */
#define WII_DI_SYSTEM_AREA_SIZE 0x50000u

/** @brief `/dev/di` ioctl commands (Dolphin `DIDevice::DIIoctl`). */
enum wii_di_command
{
   WII_DI_INQUIRY = 0x12,
   WII_DI_READ_DISK_ID = 0x70,
   WII_DI_READ = 0x71,
   WII_DI_GET_LENGTH = 0x83,
   WII_DI_GET_COVER_STATUS = 0x88,
   WII_DI_RESET = 0x8A,
   WII_DI_OPEN_PARTITION = 0x8B,
   WII_DI_CLOSE_PARTITION = 0x8C,
   WII_DI_UNENCRYPTED_READ = 0x8D,
   WII_DI_SEEK = 0xAB,
   WII_DI_REQUEST_ERROR = 0xE0
};

/** @brief `/dev/di` results (Dolphin `DIDevice::DIResult`). */
enum wii_di_result
{
   WII_DI_SUCCESS = 1,
   WII_DI_DRIVE_ERROR = 2,
   WII_DI_COVER_CLOSED = 4,
   WII_DI_READ_TIMED_OUT = 16,
   WII_DI_SECURITY_ERROR = 32,
   WII_DI_VERIFY_ERROR = 64,
   WII_DI_BAD_ARGUMENT = 128
};

/** @brief An open disc image. */
typedef struct wii_di
{
   FILE *image;           /**< Image file, or NULL when none is attached. */
   uint64_t size;         /**< Image size in bytes. */
   uint32_t last_length;  /**< Byte length of the last completed transfer. */
} wii_di;

/**
 * @brief Open a raw disc image.
 *
 * @param di   State to initialise.
 * @param path Host path of the image.
 *
 * @return true on success; false for NULL arguments, a file that cannot be
 *         opened, or an empty image. On failure @p di is left clear.
 */
bool
wii_di_init(wii_di *di, const char *path);

/** @brief Close the image and clear @p di. Safe on a clear state. */
void
wii_di_close(wii_di *di);

/**
 * @brief Read bytes from the image.
 *
 * @param di      Open image.
 * @param offset  Byte offset into the image.
 * @param[out] buffer Receives @p length bytes.
 * @param length  Bytes to read.
 *
 * @return false for a read outside the image, an oversized offset, or a short
 *         read; true otherwise. A zero-length read succeeds without touching
 *         @p buffer.
 */
bool
wii_di_read(wii_di *di, uint64_t offset, void *buffer, size_t length);

#ifdef __cplusplus
}
#endif

/** @} */
