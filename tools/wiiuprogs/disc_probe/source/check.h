/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Is what a reader gives the data of a Wii disc? Needs no key. */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Read `size` bytes at `offset` of the disc. */
typedef bool (*check_read)(void *context, uint64_t offset, void *data, uint32_t size);
typedef void (*check_report)(const char *format, ...);

/* The check needs this much memory. */
#define CHECK_BUFFER 0x18000u

typedef struct check_result
{
   bool is_wii_disc;    /* It has the magic of one. */
   bool table_matches;  /* The game's hash table has the hash its TMD gives. */
   uint64_t data;       /* Where the game's data starts, and its size. */
   uint64_t data_size;
} check_result;

/* `buffer` has CHECK_BUFFER bytes. */
check_result
check_disc(check_read read, void *context, uint8_t *buffer, check_report report);
