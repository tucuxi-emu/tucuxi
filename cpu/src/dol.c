/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/dol.h"

#include <stdio.h>
#include <string.h>

#define DOL_HEADER_SIZE 0x100u

static void
set_error(char *error, size_t error_size, const char *message)
{
   if (error && error_size) {
      snprintf(error, error_size, "%s", message);
   }
}

static bool
is_ram(const wii_memory *memory, uint32_t address, uint32_t size)
{
   const uint64_t end = (uint64_t) address + size;

   return (address >= WII_MEM1_BASE &&
           end <= (uint64_t) WII_MEM1_BASE + memory->mem1_size) ||
          (address >= WII_MEM1_UNC_BASE &&
           end <= (uint64_t) WII_MEM1_UNC_BASE + memory->mem1_size) ||
          (address >= WII_MEM2_BASE &&
           end <= (uint64_t) WII_MEM2_BASE + memory->mem2_size) ||
          (address >= WII_MEM2_UNC_BASE &&
           end <= (uint64_t) WII_MEM2_UNC_BASE + memory->mem2_size);
}

/* The low physical aliases of MEM1 and MEM2. A boot program that starts in
 * real mode (address translation off, e.g. a channel's NAND loader) names a
 * physical entry point even though its sections are linked at cached
 * addresses. */
static bool
is_physical_ram(const wii_memory *memory, uint32_t address, uint32_t size)
{
   const uint64_t end = (uint64_t) address + size;

   return end <= memory->mem1_size ||
          (address >= 0x10000000u && end <= 0x10000000u + (uint64_t) memory->mem2_size);
}

static bool
validate_section(const wii_memory *memory,
                 size_t file_size,
                 uint32_t file_offset,
                 uint32_t address,
                 uint32_t size,
                 char *error,
                 size_t error_size)
{
   if (size == 0) {
      return true;
   }
   if ((uint64_t) file_offset + size > file_size) {
      set_error(error, error_size, "section extends past end of file");
      return false;
   }
   if (!is_ram(memory, address, size)) {
      set_error(error, error_size, "section outside guest RAM");
      return false;
   }
   return true;
}

static bool
copy_section(wii_memory *memory,
             const uint8_t *file,
             size_t file_size,
             uint32_t file_offset,
             uint32_t address,
             uint32_t size,
             uint32_t *min_address,
             uint32_t *max_address,
             char *error,
             size_t error_size)
{
   if (!validate_section(memory, file_size, file_offset, address, size,
                         error, error_size)) {
      return false;
   }
   if (size == 0) {
      return true;
   }

   if (!wii_mem_write_bytes(memory, address, file + file_offset, size)) {
      set_error(error, error_size, "failed to copy section");
      return false;
   }

   if (address < *min_address) {
      *min_address = address;
   }
   if (address + size > *max_address) {
      *max_address = address + size;
   }
   return true;
}

bool
wii_load_dol(wii_memory *memory,
             const void *data,
             size_t size,
             wii_image_info *info,
             char *error,
             size_t error_size)
{
   const uint8_t *file = data;
   uint32_t text_offset[7];
   uint32_t data_offset[11];
   uint32_t text_address[7];
   uint32_t data_address[11];
   uint32_t text_size[7];
   uint32_t data_size[11];
   uint32_t bss_address;
   uint32_t bss_size;
   uint32_t entry;

   if (!memory || !file || !info) {
      set_error(error, error_size, "invalid argument");
      return false;
   }
   if (size < DOL_HEADER_SIZE) {
      set_error(error, error_size, "file too small for DOL header");
      return false;
   }

   for (unsigned i = 0; i < 7; i++) {
      text_offset[i] = wii_load_be32(file + 0x00 + i * 4);
      text_address[i] = wii_load_be32(file + 0x48 + i * 4);
      text_size[i] = wii_load_be32(file + 0x90 + i * 4);
   }
   for (unsigned i = 0; i < 11; i++) {
      data_offset[i] = wii_load_be32(file + 0x1C + i * 4);
      data_address[i] = wii_load_be32(file + 0x64 + i * 4);
      data_size[i] = wii_load_be32(file + 0xAC + i * 4);
   }

   bss_address = wii_load_be32(file + 0xD8);
   bss_size = wii_load_be32(file + 0xDC);
   entry = wii_load_be32(file + 0xE0);

   if (entry == 0 || (entry & 3) != 0) {
      set_error(error, error_size, "invalid entry point");
      return false;
   }

   memset(info, 0, sizeof(*info));
   info->text_min = UINT32_MAX;
   info->data_min = UINT32_MAX;

   /* Reject the whole image before modifying guest RAM. */
   for (unsigned i = 0; i < 7; i++) {
      if (!validate_section(memory, size, text_offset[i], text_address[i],
                            text_size[i], error, error_size)) {
         return false;
      }
   }
   for (unsigned i = 0; i < 11; i++) {
      if (!validate_section(memory, size, data_offset[i], data_address[i],
                            data_size[i], error, error_size)) {
         return false;
      }
   }
   if (bss_size && !is_ram(memory, bss_address, bss_size)) {
      set_error(error, error_size, "BSS outside guest RAM");
      return false;
   }
   if (!is_ram(memory, entry, 4) && !is_physical_ram(memory, entry, 4)) {
      set_error(error, error_size, "entry point outside guest RAM");
      return false;
   }

   /* BSS first, so a section it overlaps wins: some boot programs (channel
    * NAND loaders) declare a BSS inside their own data section. */
   if (bss_size) {
      if (!wii_mem_zero(memory, bss_address, bss_size)) {
         set_error(error, error_size, "failed to zero BSS");
         return false;
      }
   }

   for (unsigned i = 0; i < 7; i++) {
      if (!copy_section(memory, file, size, text_offset[i], text_address[i],
                        text_size[i], &info->text_min, &info->text_max,
                        error, error_size)) {
         return false;
      }
   }

   for (unsigned i = 0; i < 11; i++) {
      if (!copy_section(memory, file, size, data_offset[i], data_address[i],
                        data_size[i], &info->data_min, &info->data_max,
                        error, error_size)) {
         return false;
      }
   }

   if (info->text_min == UINT32_MAX) {
      info->text_min = 0;
   }
   if (info->data_min == UINT32_MAX) {
      info->data_min = 0;
   }

   info->entry = entry;
   info->bss_address = bss_address;
   info->bss_size = bss_size;
   return true;
}

bool
wii_load_elf(wii_memory *memory,
             const void *data,
             size_t size,
             wii_image_info *info,
             char *error,
             size_t error_size)
{
   const uint8_t *file = data;
   uint32_t program_offset;
   uint16_t program_entry_size;
   uint16_t program_count;
   uint32_t entry;

   if (!memory || !file || !info) {
      set_error(error, error_size, "invalid argument");
      return false;
   }
   if (size < 0x34) {
      set_error(error, error_size, "file too small for ELF header");
      return false;
   }
   if (memcmp(file, "\x7f" "ELF", 4) != 0) {
      set_error(error, error_size, "not an ELF file");
      return false;
   }
   if (file[4] != 1 || file[5] != 2) {
      set_error(error, error_size, "expected ELF32 big-endian");
      return false;
   }
   if (wii_load_be16(file + 0x10) != 2) {
      set_error(error, error_size, "expected ET_EXEC");
      return false;
   }
   if (wii_load_be16(file + 0x12) != 20) {
      set_error(error, error_size, "expected PowerPC machine");
      return false;
   }

   entry = wii_load_be32(file + 0x18);
   program_offset = wii_load_be32(file + 0x1C);
   program_entry_size = wii_load_be16(file + 0x2A);
   program_count = wii_load_be16(file + 0x2C);

   if (program_entry_size < 0x20 || program_count == 0) {
      set_error(error, error_size, "invalid program header table");
      return false;
   }
   if ((uint64_t) program_offset +
       (uint64_t) program_entry_size * program_count > size) {
      set_error(error, error_size, "program header table past end of file");
      return false;
   }

   memset(info, 0, sizeof(*info));
   info->text_min = UINT32_MAX;
   info->data_min = UINT32_MAX;

   /* Validate every loadable segment and the entry point before changing
    * guest RAM, so a malformed later segment cannot leave a partial image. */
   for (uint16_t i = 0; i < program_count; i++) {
      const uint8_t *header = file + program_offset + i * program_entry_size;
      const uint32_t type = wii_load_be32(header + 0x00);
      const uint32_t offset = wii_load_be32(header + 0x04);
      const uint32_t virtual_address = wii_load_be32(header + 0x08);
      const uint32_t physical_address = wii_load_be32(header + 0x0C);
      const uint32_t file_size = wii_load_be32(header + 0x10);
      const uint32_t memory_size = wii_load_be32(header + 0x14);
      const uint32_t address = physical_address ? physical_address
                                                : virtual_address;

      if (type != 1) {
         continue;
      }
      if ((uint64_t) offset + file_size > size) {
         set_error(error, error_size, "segment extends past end of file");
         return false;
      }
      if (memory_size < file_size) {
         set_error(error, error_size,
                   "segment memory size smaller than file size");
         return false;
      }
      if (!is_ram(memory, address, memory_size)) {
         set_error(error, error_size, "segment outside guest RAM");
         return false;
      }
   }
   if (!is_ram(memory, entry, 4)) {
      set_error(error, error_size, "entry point outside guest RAM");
      return false;
   }

   for (uint16_t i = 0; i < program_count; i++) {
      const uint8_t *header = file + program_offset + i * program_entry_size;
      uint32_t type = wii_load_be32(header + 0x00);
      uint32_t offset = wii_load_be32(header + 0x04);
      uint32_t virtual_address = wii_load_be32(header + 0x08);
      uint32_t physical_address = wii_load_be32(header + 0x0C);
      uint32_t file_size = wii_load_be32(header + 0x10);
      uint32_t memory_size = wii_load_be32(header + 0x14);
      uint32_t address;

      if (type != 1) {
         continue;
      }

      address = physical_address ? physical_address : virtual_address;

      if (file_size &&
          !wii_mem_write_bytes(memory, address, file + offset, file_size)) {
         set_error(error, error_size, "failed to copy segment");
         return false;
      }
      if (memory_size > file_size &&
          !wii_mem_zero(memory, address + file_size, memory_size - file_size)) {
         set_error(error, error_size, "failed to zero segment tail");
         return false;
      }

      if (address < info->text_min) {
         info->text_min = address;
      }
      if (address + memory_size > info->text_max) {
         info->text_max = address + memory_size;
      }
   }

   if (info->text_min == UINT32_MAX) {
      info->text_min = 0;
   }

   info->entry = entry;
   info->data_min = info->text_min;
   info->data_max = info->text_max;
   return true;
}

/* libogc's argv record (struct __argv) follows the "_arg" marker. */
#define ARGV_MAGIC 0x5F617267u /* "_arg" */
#define ARGV_LINE_MAX 4096u

bool
wii_image_set_argv(wii_memory *memory, const wii_image_info *info, const char *const *args,
                   unsigned count)
{
   if (!memory || !info || !args || count == 0) {
      return false;
   }
   uint32_t marker = 0;
   if (!wii_mem_read(memory, info->entry + 4u, 4, &marker) || marker != ARGV_MAGIC) {
      return false;
   }

   char line[ARGV_LINE_MAX];
   uint32_t length = 0;
   for (unsigned i = 0; i < count; i++) {
      const size_t size = strlen(args[i]) + 1u;
      if (size > sizeof(line) - length) {
         return false;
      }
      memcpy(line + length, args[i], size);
      length += (uint32_t) size;
   }

   /* Past everything the image occupies, BSS included: crt0 clears BSS
    * before __CheckARGV reads the line. */
   uint32_t end = info->text_max > info->data_max ? info->text_max : info->data_max;
   const uint32_t bss_end = info->bss_address + info->bss_size;
   if (info->bss_address && bss_end > end) {
      end = bss_end;
   }
   const uint32_t address = (end + 31u) & ~31u;
   if (!is_ram(memory, address, length) ||
       !wii_mem_write_bytes(memory, address, line, length)) {
      return false;
   }
   const uint32_t record[6] = { ARGV_MAGIC, address, length, 0, 0, 0 };
   for (unsigned i = 0; i < 6; i++) {
      if (!wii_mem_write(memory, info->entry + 8u + i * 4u, 4, record[i])) {
         return false;
      }
   }
   return true;
}
