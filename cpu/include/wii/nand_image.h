/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file nand_image.h
 * @brief The Wii's NAND kept in one checked file (ADR 0020).
 *
 * @defgroup wii_nand_image NAND file
 * @{
 *
 * The file is a tree of 16 KiB blocks. Every reference to a block carries the
 * CRC-32C of what must be in it, so reading a block also checks it:
 *
 *     header (blocks 0 and 1, in turn)
 *       -> table: references to the node blocks
 *            -> node blocks: names, attributes, sizes, 255 to a block
 *                 -> the file's block list, or its only block
 *                      -> data
 *
 * All but data blocks begin with a ::wii_nand_image_header, after btrfs's:
 * checksum, file system ID, own place, generation and owner. A block from
 * another file, another time or another place is recognised as such.
 *
 * Nothing in use is ever written over. A change goes to free blocks, and
 * wii_nand_image_commit() then writes the lists that lead to it, reads all of
 * it back, and only then replaces the older of the two headers. Until that
 * write the file holds the old state, and after it the new one. The blocks of
 * the state before stay untouched until the next commit, so that opening can
 * go back to it when the newest one is damaged. What counts in a header fits in
 * one 512-byte sector, which cards write whole.
 *
 * A Wii's NAND is small: the whole index is kept in memory (about 0.5 MiB for
 * a full one), and the free blocks are found by walking it. That is why there
 * are no balanced trees and no allocation tree.
 *
 * All numbers in the file are big-endian. Results are WII_FS_* codes.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wii/nand.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Size of a block: a cluster of the Wii's NAND. */
#define WII_NAND_IMAGE_BLOCK 0x4000u
/** @brief Most blocks in the file: the Wii's 512 MiB, and room for lists. */
#define WII_NAND_IMAGE_MAX_BLOCKS 0x8400u
/** @brief Most files and directories, as on a Wii. */
#define WII_NAND_IMAGE_MAX_NODES 0x17FFu
/** @brief Version of the format, in the header blocks. */
#define WII_NAND_IMAGE_VERSION 1u

/**
 * @brief Start of every block except data, as it is in the file.
 *
 * Written out field by field; this struct is its description.
 */
typedef struct wii_nand_image_header
{
   uint32_t checksum;   /**< CRC-32C of the rest of the block. */
   uint32_t magic;      /**< What kind of block it is. */
   uint8_t id[16];      /**< The same in all blocks of one NAND. */
   uint64_t generation; /**< The commit that wrote it. */
   uint32_t block;      /**< Its place in the file. */
   uint32_t owner;      /**< The node a block list belongs to. */
   uint32_t count;      /**< Entries in use. */
   uint32_t reserved[5];
} wii_nand_image_header;

/** @brief Where the blocks are stored. Blocks are ::WII_NAND_IMAGE_BLOCK bytes. */
typedef struct wii_nand_image_io
{
   void *context;
   /** Read @p count blocks that follow each other. */
   bool (*read)(void *context, uint32_t block, uint32_t count, void *data);
   /** Writing past the end makes the file longer. */
   bool (*write)(void *context, uint32_t block, const void *data);
   /** Return once everything written so far is on the card. */
   bool (*flush)(void *context);
} wii_nand_image_io;

/** @brief An open NAND file. */
typedef struct wii_nand_image wii_nand_image;

/** @brief What opening found. */
typedef struct wii_nand_image_report
{
   uint64_t generation; /**< The state that was opened. */
   bool rolled_back;    /**< The newest state was damaged; this is the one before. */
   /** One header is not whole. The power went while a change was being made, and
    *  this is the state before it, or the header was damaged later. */
   bool header_damaged;
} wii_nand_image_report;

/** @brief What a node is. */
typedef struct wii_nand_image_info
{
   bool directory;
   uint32_t size; /**< Bytes; 0 for a directory. */
   wii_nand_attr attr;
} wii_nand_image_info;

/** @brief CRC-32C (Castagnoli), continuing from @p crc; start with 0. */
uint32_t
wii_nand_image_crc(uint32_t crc, const void *data, size_t size);

/**
 * @brief Make an empty NAND. What the storage held is lost.
 *
 * @param id  Any 16 bytes that differ between NANDs.
 */
int32_t
wii_nand_image_format(const wii_nand_image_io *io, const uint8_t id[16]);

/**
 * @brief Open the newest state that is whole.
 *
 * Checks the header and the index, not the data: that is checked as it is
 * read, or all at once by wii_nand_image_check().
 *
 * @param report  What was found; may be NULL.
 * @return NULL if there is no usable state, or no memory.
 */
wii_nand_image *
wii_nand_image_open(const wii_nand_image_io *io, wii_nand_image_report *report);

/** @brief Free the image. Changes since the last commit are lost. */
void
wii_nand_image_close(wii_nand_image *image);

/**
 * @brief Find a file or directory.
 *
 * @param[out] node  Its number, good until it is removed or replaced.
 */
int32_t
wii_nand_image_find(const wii_nand_image *image, const char *path, uint32_t *node);

/** @brief What a node is. */
int32_t
wii_nand_image_info_of(const wii_nand_image *image, uint32_t node, wii_nand_image_info *info);

/** @brief Create an empty file or a directory in an existing directory: its
 *  parent is ::WII_FS_ENOENT when missing and ::WII_FS_EINVAL when a file. */
int32_t
wii_nand_image_create(wii_nand_image *image, const char *path, bool directory,
                      const wii_nand_attr *attr, uint32_t *node);

/** @brief Change a node's attributes. */
int32_t
wii_nand_image_set_attr(wii_nand_image *image, uint32_t node, const wii_nand_attr *attr);

/** @brief Blocks of data and nodes in a tree, with @p node itself. */
void
wii_nand_image_tree_usage(const wii_nand_image *image, uint32_t node, uint32_t *blocks,
                          uint32_t *nodes);

/** @brief Remove a file, or a directory with everything in it. */
int32_t
wii_nand_image_remove(wii_nand_image *image, const char *path);

/** @brief Move a node; a target of the same kind is replaced. */
int32_t
wii_nand_image_rename(wii_nand_image *image, const char *from, const char *to);

/** @brief Call @p fn with each name in a directory, in no particular order. */
int32_t
wii_nand_image_list(const wii_nand_image *image, uint32_t node, wii_nand_name_fn fn, void *context);

/**
 * @brief Read from a file.
 *
 * @return Bytes read, fewer at the end; ::WII_FS_ECORRUPT if a block is not
 *         what was written.
 */
int32_t
wii_nand_image_read(wii_nand_image *image, uint32_t node, uint32_t position, void *data,
                    uint32_t size);

/**
 * @brief Write to a file, from at most its end.
 *
 * The last block is kept in memory until another one is needed, so that many
 * small writes are one on the card.
 *
 * @return @p size or an error, ::WII_FS_ENOSPC when full. An error may leave
 *         part of the change; roll back or go on.
 */
int32_t
wii_nand_image_write(wii_nand_image *image, uint32_t node, uint32_t position, const void *data,
                     uint32_t size);

/** @brief Make a file empty. */
int32_t
wii_nand_image_truncate(wii_nand_image *image, uint32_t node);

/**
 * @brief Make all changes since the last commit permanent, all or none.
 *
 * What was written is read back and compared before the header changes. After
 * an error the image takes no more changes until wii_nand_image_rollback().
 */
int32_t
wii_nand_image_commit(wii_nand_image *image);

/** @brief Forget all changes since the last commit. Node numbers may change. */
int32_t
wii_nand_image_rollback(wii_nand_image *image);

/**
 * @brief Read and check every block of every file.
 *
 * @param[out] first  A node with a damaged block, if there is one; may be NULL.
 * @return Damaged blocks, or an error.
 */
int32_t
wii_nand_image_check(wii_nand_image *image, uint32_t *first);

/** @brief Blocks in use, and those that new data can take. */
void
wii_nand_image_usage(const wii_nand_image *image, uint32_t *used, uint32_t *available);

#ifdef __cplusplus
}
#endif

/** @} */
