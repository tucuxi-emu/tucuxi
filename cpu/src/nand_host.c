/* SPDX-License-Identifier: GPL-2.0-or-later */
/* POSIX directory calls are outside C99; request them explicitly because the
 * library builds with -std=c99. flock() is outside POSIX as well. */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE

#include "nand_host.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#ifndef __WIIU__
#include <sys/file.h>
#endif
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static wii_nand_host_kind
kind_of(const struct stat *info, uint32_t *size)
{
   if (S_ISDIR(info->st_mode)) {
      return WII_NAND_HOST_DIR;
   }
   if (!S_ISREG(info->st_mode)) {
      return WII_NAND_HOST_OTHER;
   }
   if (size) {
      *size = info->st_size > (off_t) UINT32_MAX ? UINT32_MAX : (uint32_t) info->st_size;
   }
   return WII_NAND_HOST_FILE;
}

wii_nand_host_kind
wii_nand_host_stat(const char *path, uint32_t *size)
{
   struct stat info;

   if (size) {
      *size = 0;
   }
   if (stat(path, &info) != 0) {
      return WII_NAND_HOST_MISSING;
   }
   return kind_of(&info, size);
}

bool
wii_nand_host_mkdir(const char *path)
{
   return mkdir(path, 0777) == 0;
}

bool
wii_nand_host_rmdir(const char *path)
{
   return rmdir(path) == 0;
}

bool
wii_nand_host_sync(FILE *file)
{
   return fflush(file) == 0 && fsync(fileno(file)) == 0;
}

bool
wii_nand_host_lock(FILE *file)
{
#ifdef __WIIU__
   (void) file;
   return true;
#else
   return flock(fileno(file), LOCK_EX | LOCK_NB) == 0;
#endif
}

bool
wii_nand_host_remove(const char *path)
{
   return remove(path) == 0;
}

bool
wii_nand_host_rename(const char *from, const char *to)
{
   return rename(from, to) == 0;
}

bool
wii_nand_host_list(const char *path, wii_nand_host_entry_fn fn, void *ctx)
{
   DIR *dir = opendir(path);
   if (!dir) {
      return false;
   }

   const struct dirent *entry;
   while ((entry = readdir(dir)) != NULL) {
      if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
         continue;
      }
      if (!fn(ctx, entry->d_name)) {
         break;
      }
   }
   closedir(dir);
   return true;
}

bool
wii_nand_host_list_stat(const char *path, wii_nand_host_stat_fn fn, void *ctx)
{
   DIR *dir = opendir(path);
   if (!dir) {
      return false;
   }

   const struct dirent *entry;
   while ((entry = readdir(dir)) != NULL) {
      if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
         continue;
      }
      uint32_t size = 0;
      wii_nand_host_kind kind = WII_NAND_HOST_OTHER;
#ifdef __WIIU__
      /* devkitPPC's readdir returns the entry's stat, filled in by wut. */
      kind = kind_of(&entry->d_stat, &size);
#endif
      if (kind == WII_NAND_HOST_OTHER) {
         char child[1024];
         const int n = snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
         kind = n >= 0 && (size_t) n < sizeof(child) ? wii_nand_host_stat(child, &size)
                                                     : WII_NAND_HOST_MISSING;
      }
      if (!fn(ctx, entry->d_name, kind, size)) {
         break;
      }
   }
   closedir(dir);
   return true;
}
