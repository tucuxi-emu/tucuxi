/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file di.c
 * @brief Host-backed disc image behind `/dev/di`.
 *
 * The image is a raw dump, so a read is a seek and an fread. Sizes and
 * offsets are 64-bit in the API, but stdio only seeks with `long`; an offset
 * that does not fit, or an image larger than `long` can express, is rejected
 * rather than truncated.
 */

#include "wii/di.h"

#include <limits.h>
#include <string.h>

bool
wii_di_init(wii_di *di, const char *path)
{
   if (!di) {
      return false;
   }
   memset(di, 0, sizeof(*di));
   if (!path || path[0] == '\0') {
      return false;
   }

   FILE *image = fopen(path, "rb");
   if (!image) {
      return false;
   }
   if (fseek(image, 0, SEEK_END) != 0) {
      fclose(image);
      return false;
   }
   const long end = ftell(image);
   if (end <= 0) {
      fclose(image);
      return false;
   }
   rewind(image);

   di->image = image;
   di->size = (uint64_t) end;
   return true;
}

void
wii_di_close(wii_di *di)
{
   if (!di) {
      return;
   }
   if (di->image) {
      fclose(di->image);
   }
   memset(di, 0, sizeof(*di));
}

bool
wii_di_read(wii_di *di, uint64_t offset, void *buffer, size_t length)
{
   if (!di || !di->image || (!buffer && length != 0)) {
      return false;
   }
   if (length == 0) {
      return true;
   }
   if (offset > di->size || (uint64_t) length > di->size - offset) {
      return false;
   }
   if (offset > (uint64_t) LONG_MAX) {
      return false;
   }
   if (fseek(di->image, (long) offset, SEEK_SET) != 0) {
      return false;
   }
   return fread(buffer, 1, length, di->image) == length;
}
