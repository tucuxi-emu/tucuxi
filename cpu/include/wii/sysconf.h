/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file sysconf.h
 * @brief Default Wii system settings: SYSCONF and setting.txt images.
 *
 * @defgroup wii_sysconf SYSCONF
 * @{
 *
 * The Wii keeps its settings in two NAND files that every SDK (and libogc's
 * `CONF_Init`, called from `SYS_Init`) reads at boot:
 *
 * - `/shared2/sys/SYSCONF`, a 0x4000-byte binary store:
 *
 *   | Offset | Size | Content |
 *   |---|---|---|
 *   | 0x0000 | 4 | magic `SCv0` |
 *   | 0x0004 | 2 | item count N (big-endian) |
 *   | 0x0006 | 2*N | offset of each item from the start of the file |
 *   | 0x0006+2N | 2 | offset of the end of the last item |
 *   | ... | | items, packed |
 *   | 0x3FFC | 4 | footer `SCed` |
 *
 *   An item starts with one byte: type in bits 5-7, name length minus one in
 *   bits 0-4. The name (no terminator) follows, then the data: big array
 *   (type 1) = u16 length-1 then data; small array (2) = u8 length-1 then
 *   data; byte (3), short (4), long (5), long long (6) and bool (7) hold 1,
 *   2, 4, 8 and 1 bytes.
 *
 * - `/title/00000001/00000002/data/setting.txt`, 0x100 bytes of `KEY=VALUE`
 *   lines ending in CR LF, encrypted by XOR with a rotating key (start
 *   0x73B5DBFA, rotated left by one bit per byte).
 *
 * Sources: WiiBrew "/shared2/sys/SYSCONF" and "setting.txt"; libogc
 * `libogc/conf.c` (reader, item sizes, the XOR key); Dolphin
 * `Source/Core/Core/SysConf.cpp` (writer, default items).
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Size of `/shared2/sys/SYSCONF`. */
#define WII_SYSCONF_SIZE 0x4000u
/** @brief Size of `setting.txt`. */
#define WII_SETTING_TXT_SIZE 0x100u

/** @brief NAND path of SYSCONF. */
#define WII_SYSCONF_PATH "/shared2/sys/SYSCONF"
/** @brief NAND path of setting.txt. */
#define WII_SETTING_TXT_PATH "/title/00000001/00000002/data/setting.txt"

/** @brief SYSCONF item types, as stored in bits 5-7 of the item header. */
typedef enum wii_sysconf_type
{
   WII_SYSCONF_BIGARRAY = 1,
   WII_SYSCONF_SMALLARRAY = 2,
   WII_SYSCONF_BYTE = 3,
   WII_SYSCONF_SHORT = 4,
   WII_SYSCONF_LONG = 5,
   WII_SYSCONF_LONGLONG = 6,
   WII_SYSCONF_BOOL = 7
} wii_sysconf_type;

/** @brief Size of `BT.DINF`: a count and 16 (address, name) records. */
#define WII_SYSCONF_BT_DINF_SIZE 0x461u
/** @brief Size of `BT.CDIF`: a count and 6 (address, name, link key) records. */
#define WII_SYSCONF_BT_CDIF_SIZE 0x205u

/** @brief Whether the Wii MotionPlus video was seen on this console. */
#define WII_SYSCONF_MOTIONPLUS_MOVIE "MPLS.MOVIE"

/** @brief Choices for the generated default settings. */
typedef struct wii_sysconf_options
{
   /** `IPL.LNG`: 0 Japanese, 1 English, 2 German, 3 French, ... */
   uint8_t language;
   /** `IPL.AR`: 0 for 4:3, 1 for 16:9. */
   uint8_t widescreen;
   /** `IPL.PGS`: 1 to prefer progressive scan. */
   uint8_t progressive;
   /** `IPL.E60`: 1 to allow PAL60 (EuRGB60). Only for a PAL console: the SDK
    *  stops a program that changes to it from NTSC. */
   uint8_t eurgb60;
   /** `BT.BAR`: 0 sensor bar below the screen, 1 above. */
   uint8_t sensor_bar_top;
   /** True to register one Wii Remote in `BT.DINF`. */
   bool has_remote;
   /** Bluetooth address of the registered remote (as stored, MSB first). */
   uint8_t remote_bdaddr[6];
} wii_sysconf_options;

/**
 * @brief Fill options with the defaults: English, 4:3, interlaced, no
 *        EuRGB60, sensor bar on top, no registered remote.
 */
void
wii_sysconf_default_options(wii_sysconf_options *options);

/**
 * @brief Build a SYSCONF image.
 *
 * Items: `BT.DINF`, `BT.CDIF`, `BT.SENS`, `BT.BAR`, `BT.SPKV`, `BT.MOT`,
 * `IPL.CB`, `IPL.AR`, `IPL.SSV`, `IPL.LNG`, `IPL.SADR`, `IPL.CD`,
 * `IPL.CD2`, `IPL.EULA`, `IPL.PGS`, `IPL.E60`, `IPL.DH`, `IPL.SND`,
 * `IPL.IDL`, `IPL.NIK`, `IPL.PC`, `NET.WCFG`, `MPLS.MOVIE`.
 *
 * @param options      Settings to encode, or NULL for the defaults.
 * @param[out] image   Receives the image.
 * @param image_size   Must be at least ::WII_SYSCONF_SIZE.
 *
 * @return false if @p image is too small.
 */
bool
wii_sysconf_build(const wii_sysconf_options *options, uint8_t *image, size_t image_size);

/**
 * @brief Find an item in a SYSCONF image.
 *
 * @param image        SYSCONF image.
 * @param image_size   Size of @p image.
 * @param name         Item name, such as "IPL.LNG".
 * @param[out] type    Receives the item type; may be NULL.
 * @param[out] data    Receives a pointer to the item's data; may be NULL.
 * @param[out] length  Receives the data length; may be NULL.
 *
 * @return false if the image is malformed or the item is absent.
 */
bool
wii_sysconf_find(const uint8_t *image, size_t image_size, const char *name,
                 wii_sysconf_type *type, const uint8_t **data, size_t *length);

/**
 * @brief Add a yes or no item to a SYSCONF image that lacks it.
 *
 * @return true if the image changed; false if it has the item, is malformed
 *         or is full.
 */
bool
wii_sysconf_add_bool(uint8_t *image, size_t image_size, const char *name, bool value);

/**
 * @brief Register a Wii Remote as paired, as the System Menu does after
 *        syncing one.
 *
 * `BT.DINF` holds a count, 10 registered (address, name) records and the
 * remotes active in player slots 1-4. The remote is added to the registered
 * list unless it is there already, and becomes the active remote of
 * @p slot. Names are "Nintendo RVL-CNT-01".
 *
 * @param image       SYSCONF image to change in place.
 * @param image_size  Size of @p image.
 * @param slot        Player slot 0-3.
 * @param bdaddr      Address in Bluetooth wire order (least significant
 *                    byte first); SYSCONF stores it reversed.
 *
 * @return true if the image changed; false if it already described the
 *         remote, or has no `BT.DINF`, or the slot or registered list is
 *         full.
 */
bool
wii_sysconf_register_remote(uint8_t *image, size_t image_size, unsigned slot,
                            const uint8_t bdaddr[6]);

/**
 * @brief Build an encrypted setting.txt for a USA NTSC console.
 *
 * Plain text: `AREA=USA`, `MODEL=RVL-001(USA)`, `DVD=0`, `MPCH=0x7FFE`,
 * `CODE=LU`, `SERNO=000000000`, `VIDEO=NTSC`, `GAME=US`.
 *
 * @param[out] image  Receives the encrypted file.
 * @param image_size  Must be at least ::WII_SETTING_TXT_SIZE.
 *
 * @return false if @p image is too small.
 */
bool
wii_setting_txt_build(uint8_t *image, size_t image_size);

/**
 * @brief Encrypt or decrypt setting.txt in place (the cipher is an XOR).
 *
 * @param data   Buffer to transform.
 * @param size   Bytes to transform, normally ::WII_SETTING_TXT_SIZE.
 */
void
wii_setting_txt_crypt(uint8_t *data, size_t size);

#ifdef __cplusplus
}
#endif

/** @} */
