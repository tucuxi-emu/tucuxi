/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file nand.h
 * @brief The Wii NAND filesystem, backed by a host directory.
 *
 * @defgroup wii_nand NAND filesystem
 * @{
 *
 * IOS's FS module serves the NAND through `/dev/fs` ioctls and through
 * descriptors opened on file paths. This module implements those operations
 * over a host directory (the "NAND root"): NAND path `/shared2/sys/SYSCONF`
 * is host file `<root>/shared2/sys/SYSCONF`. See ADR 0005 for why it is a
 * host tree rather than a NAND image.
 *
 * Results are IOS FS result codes (::WII_FS_OK or a negative `WII_FS_E*`),
 * the values the guest sees, so the IOS front end passes them through.
 *
 * Path rules, applied to every guest path before it touches the host:
 *
 * - it starts with '/', is shorter than ::WII_NAND_PATH_MAX (64, NUL
 *   included) and does not end in '/' (except the root "/" where allowed);
 * - components are 1 to ::WII_NAND_NAME_MAX (12) bytes, at most
 *   ::WII_NAND_MAX_DEPTH (8) of them (else ::WII_FS_ETOOMANYPATHCOMP);
 * - host-safety rules beyond IOS: "." and ".." components, '\\', ':' and
 *   control characters are rejected with ::WII_FS_EINVAL, so no guest path
 *   can name anything outside the root.
 *
 * Not modelled: owner/permission enforcement (every caller has full access),
 * persistence of attributes across runs (they live in a fixed in-memory
 * table; untracked entries report ::WII_NAND_DEFAULT_PERM), and NAND
 * capacity limits.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "wii/sysconf.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @name IOS FS result codes
 * Sources: Dolphin `Core/IOS/FS/FileSystem.h` (`ResultCode`, `ConvertResult`)
 * and libogc `isfs.h` (`ISFS_EINVAL`).
 * @{ */
#define WII_FS_OK                   0
#define WII_FS_EINVAL            (-101)
#define WII_FS_EACCESS           (-102)
#define WII_FS_ECORRUPT          (-103)
#define WII_FS_EEXIST            (-105)
#define WII_FS_ENOENT            (-106)
#define WII_FS_EFSTFULL          (-107)
#define WII_FS_ENOSPC            (-108)
#define WII_FS_EFDEXHAUSTED      (-109)
#define WII_FS_ETOOMANYPATHCOMP  (-110)
#define WII_FS_EINUSE            (-111)
#define WII_FS_ENOTEMPTY         (-115)
#define WII_FS_EUNKNOWN          (-117)
/** @} */

/** @brief Path buffer size, NUL included (IPC_MAXPATH_LEN). */
#define WII_NAND_PATH_MAX 64u
/** @brief Longest path component. */
#define WII_NAND_NAME_MAX 12u
/** @brief Most components in a path. */
#define WII_NAND_MAX_DEPTH 8u
/** @brief Files IOS FS can hold open at once. */
#define WII_NAND_MAX_FILES 16u
/** @brief Attribute records kept in memory. */
#define WII_NAND_MAX_ATTRS 64u
/** @brief Longest host root path, NUL included. */
#define WII_NAND_ROOT_MAX 192u
/** @brief Cluster size reported by GetStats and GetUsage. */
#define WII_NAND_CLUSTER_SIZE 0x4000u
/** @brief Permission reported for entries with no attribute record (read/write). */
#define WII_NAND_DEFAULT_PERM 3u

/** @name Open modes (IPC_OPEN_*)
 * @{ */
#define WII_NAND_MODE_READ  1u
#define WII_NAND_MODE_WRITE 2u
/** @} */

/** @brief Owner, group, permissions and attributes of a NAND entry. */
typedef struct wii_nand_attr
{
   uint32_t owner_id;
   uint16_t group_id;
   uint8_t owner_perm;
   uint8_t group_perm;
   uint8_t other_perm;
   uint8_t attributes;
} wii_nand_attr;

/** @brief GetStats result: seven words, in the order IOS returns them. */
typedef struct wii_nand_stats
{
   uint32_t cluster_size;
   uint32_t free_clusters;
   uint32_t used_clusters;
   uint32_t bad_clusters;
   uint32_t reserved_clusters;
   uint32_t free_inodes;
   uint32_t used_inodes;
} wii_nand_stats;

/** @brief Attribute record for one path, set by create or SetAttr. */
typedef struct wii_nand_attr_record
{
   bool used;
   char path[WII_NAND_PATH_MAX];
   wii_nand_attr attr;
} wii_nand_attr_record;

/** @brief One open file. */
typedef struct wii_nand_file
{
   /** Host stream, NULL when the slot is free. */
   FILE *stream;
   /** WII_NAND_MODE_* bits the file was opened with. */
   uint32_t mode;
   /** Position IOS reports; the stream is moved here before each access. */
   uint32_t position;
} wii_nand_file;

/** @brief NAND state: the host root, open files and attribute records. */
typedef struct wii_nand
{
   /** Host directory holding the NAND tree, without a trailing '/'. */
   char root[WII_NAND_ROOT_MAX];
   wii_nand_file files[WII_NAND_MAX_FILES];
   wii_nand_attr_record attrs[WII_NAND_MAX_ATTRS];
} wii_nand;

/**
 * @brief Register a Wii Remote as paired in the NAND's SYSCONF.
 *
 * Rewrites `/shared2/sys/SYSCONF` when wii_sysconf_register_remote() changes
 * it, so the guest's Bluetooth stack accepts the remote when it connects.
 *
 * @param slot    Player slot 0-3.
 * @param bdaddr  Address in Bluetooth wire order.
 *
 * @return WII_FS_OK, also when the remote was registered already;
 *         WII_FS_ENOENT without a SYSCONF; WII_FS_EUNKNOWN on a host error
 *         or a SYSCONF it cannot register the remote in.
 */
int32_t
wii_nand_register_remote(wii_nand *nand, unsigned slot, const uint8_t bdaddr[6]);

/**
 * @brief Initialise the NAND on a host directory.
 *
 * The directory must exist. Nothing is created; see
 * ::wii_nand_install_defaults.
 *
 * @param nand  NAND state.
 * @param root  Host directory; a trailing '/' is removed.
 *
 * @return false if @p root is too long or not a directory.
 */
bool
wii_nand_init(wii_nand *nand, const char *root);

/** @brief Close every open file. Call before discarding the NAND. */
void
wii_nand_close_all(wii_nand *nand);

/**
 * @brief Create SYSCONF and setting.txt (and their directories) if missing.
 *
 * Existing files are left alone, so a NAND root can carry real settings, with
 * one exception: a SYSCONF that allows EuRGB60 (`IPL.E60`) has that turned
 * off. The guest's video is NTSC, and the SDK stops a program that changes
 * from NTSC to EuRGB60.
 *
 * @param nand    NAND state.
 * @param options SYSCONF choices, or NULL for the defaults.
 *
 * @return ::WII_FS_OK, or the first error.
 */
int32_t
wii_nand_install_defaults(wii_nand *nand, const wii_sysconf_options *options);

/**
 * @brief Check a guest path against the rules in the file comment.
 *
 * @param path       NUL-terminated guest path.
 * @param allow_root True if "/" itself is acceptable.
 *
 * @return ::WII_FS_OK, ::WII_FS_EINVAL or ::WII_FS_ETOOMANYPATHCOMP.
 */
int32_t
wii_nand_check_path(const char *path, bool allow_root);

/** @brief CreateDir: the parent must exist and the path must not. */
int32_t
wii_nand_create_dir(wii_nand *nand, const char *path, const wii_nand_attr *attr);

/** @brief CreateFile: the parent must exist and the path must not. */
int32_t
wii_nand_create_file(wii_nand *nand, const char *path, const wii_nand_attr *attr);

/** @brief Delete a file, or a directory and everything in it. */
int32_t
wii_nand_delete(wii_nand *nand, const char *path);

/**
 * @brief Rename or move an entry.
 *
 * An existing target of the same kind is replaced, as IOS does; a target of
 * the other kind, a missing parent, or moving a directory into itself is
 * ::WII_FS_EINVAL / ::WII_FS_ENOENT.
 */
int32_t
wii_nand_rename(wii_nand *nand, const char *from, const char *to);

/** @brief GetAttr. "/" is accepted. */
int32_t
wii_nand_get_attr(wii_nand *nand, const char *path, wii_nand_attr *attr);

/** @brief SetAttr: records new attributes for an existing entry. */
int32_t
wii_nand_set_attr(wii_nand *nand, const char *path, const wii_nand_attr *attr);

/**
 * @brief Receives one name from ::wii_nand_list_dir.
 *
 * @return false to stop (for example when the output buffer is full); the
 *         name is then not counted.
 */
typedef bool (*wii_nand_name_fn)(void *ctx, const char *name);

/**
 * @brief ReadDir with a callback per name, in byte order.
 *
 * @param nand       NAND state.
 * @param path       Directory; "/" is accepted.
 * @param max_count  Most names to emit.
 * @param fn         Called for each name, or NULL to only count.
 * @param ctx        Passed to @p fn.
 * @param[out] count Receives all entries when @p fn is NULL, else the
 *                   number of names @p fn accepted.
 *
 * @return As ::wii_nand_read_dir.
 */
int32_t
wii_nand_list_dir(wii_nand *nand, const char *path, uint32_t max_count,
                  wii_nand_name_fn fn, void *ctx, uint32_t *count);

/**
 * @brief ReadDir: list a directory.
 *
 * Names are written packed, each followed by a NUL, in byte order (IOS
 * lists in FST order; sorting keeps the host's order out of the guest's
 * sight). Host entries whose names IOS could not hold (longer than
 * ::WII_NAND_NAME_MAX, or failing the path rules) are skipped.
 *
 * @param nand        NAND state.
 * @param path        Directory; "/" is accepted.
 * @param[out] names  Receives up to @p max_count names; NULL to only count.
 * @param capacity    Size of @p names.
 * @param max_count   Most names to write.
 * @param[out] count  Receives the entry count (all of them when @p names is
 *                    NULL, else the number written).
 *
 * @return ::WII_FS_OK, ::WII_FS_ENOENT, or ::WII_FS_EINVAL for a file.
 */
int32_t
wii_nand_read_dir(wii_nand *nand, const char *path, char *names, size_t capacity,
                  uint32_t max_count, uint32_t *count);

/**
 * @brief GetUsage: clusters and inodes used by a directory tree.
 *
 * Clusters are file sizes rounded up to ::WII_NAND_CLUSTER_SIZE; inodes count
 * the directory itself and every entry below it.
 */
int32_t
wii_nand_get_usage(wii_nand *nand, const char *path, uint32_t *clusters,
                   uint32_t *inodes);

/** @brief GetStats: usage of the whole NAND against a 512 MiB device. */
int32_t
wii_nand_get_stats(wii_nand *nand, wii_nand_stats *stats);

/**
 * @brief Open a file.
 *
 * @param nand        NAND state.
 * @param path        File path.
 * @param mode        WII_NAND_MODE_* bits; 0 opens without access.
 * @param[out] handle Receives the file slot.
 *
 * @return ::WII_FS_OK, ::WII_FS_ENOENT, ::WII_FS_EINVAL (bad path or mode, or
 *         a directory), or ::WII_FS_EFDEXHAUSTED.
 */
int32_t
wii_nand_open(wii_nand *nand, const char *path, uint32_t mode, int *handle);

/** @brief Close a file. @return ::WII_FS_OK or ::WII_FS_EINVAL. */
int32_t
wii_nand_close(wii_nand *nand, int handle);

/**
 * @brief Read from the current position.
 *
 * @return Bytes read (short at end of file), ::WII_FS_EACCESS without read
 *         mode, or ::WII_FS_EINVAL for a bad handle.
 */
int32_t
wii_nand_read(wii_nand *nand, int handle, void *buffer, uint32_t length);

/**
 * @brief Write at the current position, growing the file as needed.
 *
 * @return Bytes written, ::WII_FS_EACCESS without write mode, or an error.
 */
int32_t
wii_nand_write(wii_nand *nand, int handle, const void *buffer, uint32_t length);

/**
 * @brief Seek: whence 0 (set), 1 (current) or 2 (end).
 *
 * IOS does not allow seeking past the end of a file.
 *
 * @return The new position, or ::WII_FS_EINVAL.
 */
int32_t
wii_nand_seek(wii_nand *nand, int handle, int32_t offset, uint32_t whence);

/** @brief GetFileStats: current size and position. */
int32_t
wii_nand_file_stats(wii_nand *nand, int handle, uint32_t *size, uint32_t *position);

/**
 * @brief Delete everything under the root, leaving the root itself.
 *
 * For tools that use a temporary NAND. Open files are closed first.
 *
 * @return ::WII_FS_OK, or ::WII_FS_EUNKNOWN if something could not be removed.
 */
int32_t
wii_nand_wipe(wii_nand *nand);

#ifdef __cplusplus
}
#endif

/** @} */
