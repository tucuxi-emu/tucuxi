/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file di.h
 * @brief The disc interface (`/dev/di`), backed by a host disc image.
 *
 * @defgroup wii_di Disc interface
 * @{
 *
 * IOS's DI module serves the DVD drive through `/dev/di`. This module holds
 * the disc in the drive, an ISO or a WBFS (disc.h), and its open partition.
 *
 * On a disc with partitions, Read gives decrypted data of the open one and
 * fails without one. Any other image, such as the one a homebrew program
 * brings, has no partitions: Read gives it as it is.
 *
 * Command blocks and result codes follow Dolphin's `Core/IOS/DI/DI.cpp` and
 * the WiiBrew `/dev/di` documentation, which describe the retail IOS ABI. An
 * ioctl transfers a 0x20-byte command block in; the command's parameters sit
 * in that block, and a result code (::wii_di_result) is the ioctl return
 * value. Positions in command blocks are in 32-bit words, so the byte offset
 * of a read is `position * 4`.
 *
 * Commands that only move the drive or report its state (Seek, Reset, cover
 * status) succeed without touching the image. What a retail disc's drive
 * refuses fails with the drive's own error, which RequestError then tells.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wii/disc.h"
#include "wii/vi.h"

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

/** @brief Drive error: no such command, or not on this disc. */
#define WII_DI_ERROR_COMMAND 0x00052000u
/** @brief Drive error: a read past the end of the disc. */
#define WII_DI_ERROR_RANGE 0x00052100u
/** @brief Drive error: a sector that cannot be read. */
#define WII_DI_ERROR_READ 0x00031100u

/**
 * @brief How long a read takes, in the guest's time: ticks of the timebase
 *        before the data comes (2 ms), and bytes a second from then on.
 *
 * About what a Wii's drive does at its best; the seeks that make it slower
 * are left out. Reads cannot be instant: games ask for a few files in a row
 * and count on the first not being there before the last was asked for.
 */
#define WII_DI_READ_START (WII_VI_TB_HZ / 500u)
#define WII_DI_READ_RATE 8000000u

/** @brief `/dev/di` ioctl commands (Dolphin `DIDevice::DIIoctl`). */
enum wii_di_command
{
   WII_DI_INQUIRY = 0x12,
   WII_DI_READ_DISK_ID = 0x70,
   WII_DI_READ = 0x71,
   WII_DI_WAIT_COVER_CLOSE = 0x79,
   WII_DI_GET_COVER_REGISTER = 0x7A,
   WII_DI_NOTIFY_RESET = 0x7E,
   WII_DI_READ_PHYSICAL = 0x80,
   WII_DI_READ_COPYRIGHT = 0x81,
   WII_DI_READ_DISC_KEY = 0x82,
   WII_DI_GET_LENGTH = 0x83,
   WII_DI_GET_IMMEDIATE = 0x84,
   WII_DI_MASK_COVER = 0x85,
   WII_DI_CLEAR_COVER = 0x86,
   WII_DI_UNMASK_STATUS = 0x87,
   WII_DI_GET_COVER_STATUS = 0x88,
   WII_DI_UNMASK_COVER = 0x89,
   WII_DI_RESET = 0x8A,
   WII_DI_OPEN_PARTITION = 0x8B, /**< As an ioctlv only. */
   WII_DI_CLOSE_PARTITION = 0x8C,
   WII_DI_UNENCRYPTED_READ = 0x8D,
   WII_DI_GET_STATUS_REGISTER = 0x95,
   WII_DI_GET_CONTROL_REGISTER = 0x96,
   WII_DI_REPORT_KEY = 0xA4,
   WII_DI_SEEK = 0xAB,
   WII_DI_READ_DVD = 0xD0,
   WII_DI_READ_DVD_CONFIG = 0xD1,
   WII_DI_STOP_LASER = 0xD2,
   WII_DI_OFFSET = 0xD9,
   WII_DI_REQUEST_DISC_STATUS = 0xDB,
   WII_DI_REQUEST_RETRY_NUMBER = 0xDC,
   WII_DI_SET_MAXIMUM_ROTATION = 0xDD,
   WII_DI_REQUEST_ERROR = 0xE0,
   WII_DI_STOP_MOTOR = 0xE3,
   WII_DI_AUDIO_BUFFER_CONFIG = 0xE4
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
   wii_disc disc;
   wii_disc_info info;    /**< All clear when it is not a Wii disc. */
   wii_disc_keys keys;    /**< To open partitions with. */
   bool have_keys;
   wii_disc_partition partition;
   bool open;             /**< `partition` is one. */
   uint32_t last_length;  /**< What GetLength tells. */
   uint32_t last_error;   /**< What RequestError tells, once. */
} wii_di;

/**
 * @brief Put a disc image in the drive.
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

/** @brief Give the keys for encrypted discs; NULL takes them back. */
void
wii_di_set_keys(wii_di *di, const wii_disc_keys *keys);

/** @brief Whether the disc has partitions, so that Read needs one. */
bool
wii_di_partitioned(const wii_di *di);

/** @brief Open the partition at byte @p offset, in place of any other. */
wii_disc_result
wii_di_open_partition(wii_di *di, uint64_t offset);

/** @brief Close the open partition, if there is one. */
void
wii_di_close_partition(wii_di *di);

#ifdef __cplusplus
}
#endif

/** @} */
