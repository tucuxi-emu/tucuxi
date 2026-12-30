/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file disc.h
 * @brief Disc images: ISO and WBFS files, and the partitions in them.
 *
 * An ISO is the disc, byte for byte. A WBFS file has only the blocks of it
 * that hold data. Both may be in several files, as FAT32 has none of 4 GB:
 * `game.wbfs`, `game.wbf1`, ... and `game.iso`, `game.iso1`, ... or
 * `game.part0.iso`, `game.part1.iso`, ...
 *
 * What a game sees of its disc is one partition, encrypted with a key that is
 * itself encrypted with the console's. That key is never part of the project:
 * the caller gives it, from the console itself or from the user's own dump.
 *
 * Signatures are not checked, and of the hashes only the first, to know that
 * the key is right.
 *
 * Formats: WiiBrew "Wii disc", "Ticket" and "Title metadata", and
 * docs/disc-images.md.
 *
 * @defgroup wii_disc Disc images
 * @{
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "wii/crypto.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Most files one image may be in. */
#define WII_DISC_PARTS 10u
/** @brief Bytes of a ticket. */
#define WII_DISC_TICKET_SIZE 0x2A4u
/** @brief Size of a disc with one layer. */
#define WII_DISC_SINGLE_LAYER 0x118240000ull
/** @brief Size of a disc with two. */
#define WII_DISC_DUAL_LAYER 0x1FB4E0000ull
/** @brief Keys a console has for tickets. */
#define WII_DISC_KEYS 3u

/** @brief What came of it. */
typedef enum wii_disc_result
{
   WII_DISC_OK = 0,
   WII_DISC_MISSING,      /**< No such file. */
   WII_DISC_NOT_A_DISC,   /**< Not a Wii disc, or a container not read here. */
   WII_DISC_INCOMPLETE,   /**< Cut short, or one of its files is missing. */
   WII_DISC_NO_PARTITION, /**< No game on it, or its header makes no sense. */
   WII_DISC_NO_KEY,       /**< The keys are blank. */
   WII_DISC_WRONG_KEY,    /**< No key gives data with the right hash. */
   WII_DISC_NO_MEMORY,
   WII_DISC_BAD_LOADER    /**< Its apploader did not finish (disc_boot.h). */
} wii_disc_result;

/** @brief Say it in words, for "<name>: <text>". */
const char *
wii_disc_result_text(wii_disc_result result);

/** @brief An open image. */
typedef struct wii_disc
{
   FILE *part[WII_DISC_PARTS];
   uint64_t end[WII_DISC_PARTS]; /**< Where each part ends in the container. */
   unsigned parts;
   uint64_t size;       /**< Of the disc; what is past it cannot be read. */
   uint16_t *blocks;    /**< WBFS: where each block of the disc is, or 0. */
   uint32_t block_count;
   unsigned block_shift;
   bool two_layers;     /**< It has data past the first layer. */
} wii_disc;

/** @brief What the menu shows of a disc; nothing in it needs a key. */
typedef struct wii_disc_info
{
   char id[7];          /**< Such as "RABC01". */
   uint8_t number;      /**< 0 for the first disc. */
   uint8_t version;
   char name[65];       /**< As on the disc: ASCII, or Shift JIS. */
   uint32_t region;     /**< 0 Japan, 1 America, 2 Europe, 4 Korea. */
   bool hashed;         /**< Clusters start with hashes; retail discs do. */
   bool encrypted;
   uint64_t game;       /**< Where the game's partition is; 0: there is none. */
} wii_disc_info;

/** @brief Whether a file name is an image's, or its first part's. */
bool
wii_disc_is_image_name(const char *name);

/**
 * @brief Open an image, and the parts after it.
 *
 * Any file is taken as a raw image unless it is a WBFS; wii_disc_read_info()
 * says whether it is a Wii disc.
 */
wii_disc_result
wii_disc_open(wii_disc *disc, const char *path);

/** @brief Close it; also after a failure. */
void
wii_disc_close(wii_disc *disc);

/**
 * @brief Read the disc as it is, encrypted parts too.
 *
 * What a WBFS leaves out is zeros. @return false past the end or on an error.
 */
bool
wii_disc_read(const wii_disc *disc, uint64_t offset, void *data, size_t size);

/** @brief Read the header, the region and the list of partitions. */
wii_disc_result
wii_disc_read_info(const wii_disc *disc, wii_disc_info *info);

/** @brief The keys tickets are encrypted with. Wipe them (wii_wipe()). */
typedef struct wii_disc_keys
{
   uint8_t key[WII_DISC_KEYS][16]; /**< Normal, Korean, Wii mode's. */
} wii_disc_keys;

/** @brief Take them from a Wii U's OTP (::WII_OTP_SIZE bytes). */
void
wii_disc_keys_from_otp(wii_disc_keys *keys, const uint8_t *otp);

/** @brief An open partition. It has the disc's title key: wipe by closing. */
typedef struct wii_disc_partition
{
   const wii_disc *disc;
   uint64_t offset;     /**< On the disc. */
   uint64_t data;       /**< On the disc, of the first cluster. */
   uint64_t size;       /**< Bytes that can be read. */
   uint64_t title;
   uint32_t ios;        /**< The IOS the title asks for. */
   uint8_t ticket[WII_DISC_TICKET_SIZE];
   uint8_t *tmd;
   uint32_t tmd_size;
   bool hashed;
   bool encrypted;
   wii_aes_cbc aes;     /**< With the title key. */
   uint8_t *room;       /**< What `clusters` is in. */
   uint8_t *clusters;   /**< The last ones read, decrypted. */
   uint32_t first;      /**< Which. */
   uint32_t count;
   uint32_t loads;      /**< Times clusters were read, */
   uint64_t loaded;     /**< their bytes, */
   uint64_t read_us;    /**< the host's time for the file, */
   uint64_t decrypt_us; /**< and for the rest. */
} wii_disc_partition;

/**
 * @brief Open the partition at @p offset.
 *
 * The ticket has a number for its key. Images that were packed again may have
 * anything there, so the key is the one that gives data with the right hash.
 *
 * @param keys  May be NULL for a disc that is not encrypted.
 */
wii_disc_result
wii_disc_partition_open(wii_disc_partition *partition, const wii_disc *disc,
                        const wii_disc_info *info, uint64_t offset,
                        const wii_disc_keys *keys);

/** @brief Free it and wipe its key; also after a failure. */
void
wii_disc_partition_close(wii_disc_partition *partition);

/** @brief Read decrypted data. @return false past the end or on an error. */
bool
wii_disc_partition_read(wii_disc_partition *partition, uint64_t offset, void *data,
                        size_t size);

#ifdef __cplusplus
}
#endif

/** @} */
