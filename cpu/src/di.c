/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file di.c
 * @brief The disc in the drive behind `/dev/di`, and its open partition.
 */

#include "wii/di.h"

#include <string.h>

bool
wii_di_init(wii_di *di, const char *path)
{
   if (!di) {
      return false;
   }
   memset(di, 0, sizeof(*di));
   if (wii_disc_open(&di->disc, path) != WII_DISC_OK) {
      wii_disc_close(&di->disc);
      return false;
   }
   (void) wii_disc_read_info(&di->disc, &di->info);
   return true;
}

void
wii_di_close(wii_di *di)
{
   if (di) {
      wii_di_close_partition(di);
      wii_disc_close(&di->disc);
      wii_wipe(di, sizeof(*di));
   }
}

bool
wii_di_read(wii_di *di, uint64_t offset, void *buffer, size_t length)
{
   return di && wii_disc_read(&di->disc, offset, buffer, length);
}

void
wii_di_set_keys(wii_di *di, const wii_disc_keys *keys)
{
   if (di) {
      di->have_keys = keys != NULL;
      if (keys) {
         di->keys = *keys;
      } else {
         wii_wipe(&di->keys, sizeof(di->keys));
      }
   }
}

bool
wii_di_partitioned(const wii_di *di)
{
   return di && (di->info.hashed || di->info.encrypted);
}

wii_disc_result
wii_di_open_partition(wii_di *di, uint64_t offset)
{
   wii_di_close_partition(di);
   const wii_disc_result result = wii_disc_partition_open(
      &di->partition, &di->disc, &di->info, offset, di->have_keys ? &di->keys : NULL);
   di->open = result == WII_DISC_OK;
   if (!di->open) {
      wii_disc_partition_close(&di->partition);
   }
   return result;
}

void
wii_di_close_partition(wii_di *di)
{
   if (di && di->open) {
      wii_disc_partition_close(&di->partition);
      di->open = false;
   }
}
