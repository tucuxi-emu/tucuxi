/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file nand_mover.h
 * @brief Move the Wii's NAND from a folder into one file, on a thread.
 *
 * Versions up to 0.5.0 kept it in a folder (ADR 0020). The folder is only read,
 * and stays. Until the file is whole the folder remains the NAND, so a program
 * can be started while this runs: that ends it, and it begins again next time.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <coreinit/thread.h>

/** @brief Bytes of stack: the walk through the folders and the file code. */
#define NAND_MOVER_STACK (128u * 1024u)

/** @brief How far it is. */
typedef enum nand_mover_state
{
   NAND_MOVER_IDLE = 0,
   NAND_MOVER_MOVING,
   NAND_MOVER_DONE,
   NAND_MOVER_FAILED
} nand_mover_state;

/** @brief The thread. Give it static storage. */
typedef struct nand_mover
{
   OSThread thread;
   bool started;
   uint32_t stop;     /**< The next three are read and written atomically. */
   uint32_t state;    /**< ::nand_mover_state. */
   uint32_t percent;
   uint32_t total;    /**< Clusters. */
   int32_t result;    /**< Once it has ended. */
   uint32_t seconds;
   char file[512];
   char folder[512];
   uint8_t stack[NAND_MOVER_STACK] __attribute__((aligned(16)));
} nand_mover;

/** @brief Begin. @return false if there is no thread. */
bool
nand_mover_start(nand_mover *mover, const char *file, const char *folder);

/** @brief How far it is; @p percent is set while it moves. */
nand_mover_state
nand_mover_poll(nand_mover *mover, uint32_t *percent);

/** @brief End it, wherever it is. Call before the card goes away. */
void
nand_mover_stop(nand_mover *mover);
