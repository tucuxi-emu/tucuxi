/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Temporary NAND roots for host tests. Each test gets a fresh directory
 * under $TMPDIR (or /tmp), removed again with everything in it. Include
 * after defining _POSIX_C_SOURCE and, for macOS, _DARWIN_C_SOURCE (for
 * mkdtemp). */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "test.h"
#include "wii/nand.h"

#define NAND_TEST_PATH_MAX 512

typedef struct nand_test_root
{
   char path[WII_NAND_ROOT_MAX];
} nand_test_root;

static inline void
nand_test_root_create(nand_test_root *root)
{
   const char *base = getenv("TMPDIR");
   if (!base || base[0] == '\0') {
      base = "/tmp";
   }
   snprintf(root->path, sizeof(root->path), "%s/wii-nand-test-XXXXXX", base);
   WII_CHECK(mkdtemp(root->path) != NULL);
}

static inline void
nand_test_root_destroy(nand_test_root *root)
{
   wii_nand nand;
   if (wii_nand_init(&nand, root->path)) {
      WII_CHECK(wii_nand_wipe(&nand) == WII_FS_OK);
   }
   WII_CHECK(rmdir(root->path) == 0);
}

static inline bool
nand_test_write_host(const char *path, const void *data, size_t size)
{
   FILE *file = fopen(path, "wb");
   if (!file) {
      return false;
   }
   const bool written = fwrite(data, 1, size, file) == size;
   return fclose(file) == 0 && written;
}

static inline bool
nand_test_host_size(const char *path, uint32_t *size)
{
   struct stat info;
   if (stat(path, &info) != 0 || !S_ISREG(info.st_mode)) {
      return false;
   }
   *size = (uint32_t) info.st_size;
   return true;
}
