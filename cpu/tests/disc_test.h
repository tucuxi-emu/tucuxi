/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A made-up disc: one encrypted partition with a loader and a program,
 * written from WiiBrew's "Wii disc" and the PowerPC manual, with made-up keys.
 * The project never ships disc data. */
#pragma once

#include <stdint.h>

#include "wii/disc.h"

#define TEST_DISC_PARTITION 0x50000u
#define TEST_DISC_CLUSTERS 10u
#define TEST_DISC_SIZE (TEST_DISC_PARTITION + 0x20000u + TEST_DISC_CLUSTERS * 0x8000u)
#define TEST_DISC_DATA (TEST_DISC_CLUSTERS * 0x7C00u)
#define TEST_DISC_TITLE 0x0001000054445354ull
#define TEST_DISC_IOS 56u
#define TEST_DISC_TMD_SIZE 0x208u
/* What its loader loads: the program, and data for MEM2. */
#define TEST_DISC_ENTRY 0x80004000u
#define TEST_DISC_PROGRAM 0x3000u
#define TEST_DISC_PROGRAM_SIZE 0x40u
#define TEST_DISC_EXTRA 0x10000u
#define TEST_DISC_EXTRA_ADDRESS 0x90001000u
#define TEST_DISC_EXTRA_SIZE 0x12345u

/* The whole disc; free() it. */
uint8_t *
test_disc_make(void);

/* A byte of the decrypted partition. */
uint8_t
test_disc_plain(uint32_t offset);

/* The keys, with the right one in place `index`, and the others wrong. */
void
test_disc_keys(wii_disc_keys *keys, unsigned index);

void
test_disc_path(char *path, size_t size, const char *end);

void
test_disc_write(const char *path, const uint8_t *data, size_t size);
