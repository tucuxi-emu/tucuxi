/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/file.h"

#include <stdio.h>
#include <stdlib.h>

uint8_t *
vm_read_file(const char *path, size_t *size)
{
   FILE *file = fopen(path, "rb");
   if (!file) {
      return NULL;
   }
   if (fseek(file, 0, SEEK_END) != 0) {
      fclose(file);
      return NULL;
   }
   const long length = ftell(file);
   if (length <= 0) {
      fclose(file);
      return NULL;
   }
   rewind(file);

   uint8_t *data = malloc((size_t) length);
   if (!data) {
      fclose(file);
      return NULL;
   }
   if (fread(data, 1, (size_t) length, file) != (size_t) length) {
      free(data);
      fclose(file);
      return NULL;
   }
   fclose(file);
   *size = (size_t) length;
   return data;
}
