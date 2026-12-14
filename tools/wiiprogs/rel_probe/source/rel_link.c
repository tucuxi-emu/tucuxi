/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file rel_link.c
 * @brief Link a self-contained REL module, guest-side.
 *
 * Mirrors what Revolution OS's OSLink does for the subset a self-contained
 * module needs: the image is already at its load address, so every section
 * address is base + the file offset in the section table (the low bit is the
 * executable flag). The relocation lists are then replayed against that
 * section table and the result is flushed to memory.
 */

#include "rel_link.h"

#include <gccore.h>
#include <string.h>

#define REL_HEADER_SIZE 0x4Cu
#define REL_MAX_SECTIONS 64u
#define REL_MAX_RECORDS 65536u

#define R_PPC_NONE 0u
#define R_PPC_ADDR32 1u
#define R_PPC_ADDR24 2u
#define R_PPC_ADDR16 3u
#define R_PPC_ADDR16_LO 4u
#define R_PPC_ADDR16_HI 5u
#define R_PPC_ADDR16_HA 6u
#define R_PPC_ADDR14 7u
#define R_PPC_REL24 10u
#define R_PPC_REL14 11u
#define R_RVL_NOP 201u
#define R_RVL_SECT 202u
#define R_RVL_STOP 203u

typedef struct
{
   uint32_t id;
   uint32_t next;
   uint32_t prev;
   uint32_t section_count;
   uint32_t section_info_offset;
   uint32_t name_offset;
   uint32_t name_size;
   uint32_t version;
   uint32_t bss_size;
   uint32_t rel_offset;
   uint32_t imp_offset;
   uint32_t imp_size;
   uint8_t prolog_section;
   uint8_t epilog_section;
   uint8_t unresolved_section;
   uint8_t bss_section;
   uint32_t prolog;
   uint32_t epilog;
   uint32_t unresolved;
   uint32_t align;
   uint32_t bss_align;
   uint32_t fix_size;
} rel_header;

typedef struct
{
   uint32_t offset;
   uint32_t size;
} rel_section;

typedef struct
{
   uint32_t module_id;
   uint32_t offset;
} rel_import;

typedef struct
{
   uint32_t address;
   uint32_t size;
} loaded_section;

_Static_assert(sizeof(rel_header) == REL_HEADER_SIZE, "REL header layout");

static uint16_t
get16(const uint8_t *bytes)
{
   return (uint16_t) ((bytes[0] << 8) | bytes[1]);
}

static uint32_t
get32(const uint8_t *bytes)
{
   return ((uint32_t) bytes[0] << 24) | ((uint32_t) bytes[1] << 16) |
          ((uint32_t) bytes[2] << 8) | bytes[3];
}

static void
put16(uint8_t *bytes, uint16_t value)
{
   bytes[0] = (uint8_t) (value >> 8);
   bytes[1] = (uint8_t) value;
}

static void
put32(uint8_t *bytes, uint32_t value)
{
   bytes[0] = (uint8_t) (value >> 24);
   bytes[1] = (uint8_t) (value >> 16);
   bytes[2] = (uint8_t) (value >> 8);
   bytes[3] = (uint8_t) value;
}

static uint32_t
patch(uint8_t *at, uint32_t target, uint32_t address, uint8_t type)
{
   switch (type) {
   case R_PPC_ADDR32:
      put32(at, target);
      return REL_LINK_OK;
   case R_PPC_ADDR16:
      if (target > 0xFFFFu) {
         return REL_LINK_BRANCH_RANGE;
      }
      put16(at, (uint16_t) target);
      return REL_LINK_OK;
   case R_PPC_ADDR16_LO:
      put16(at, (uint16_t) target);
      return REL_LINK_OK;
   case R_PPC_ADDR16_HI:
      put16(at, (uint16_t) (target >> 16));
      return REL_LINK_OK;
   case R_PPC_ADDR16_HA:
      put16(at, (uint16_t) ((target + 0x8000u) >> 16));
      return REL_LINK_OK;
   case R_PPC_ADDR24: {
      if ((target & 3u) != 0 || target > 0x03FFFFFCu) {
         return REL_LINK_BRANCH_RANGE;
      }
      put32(at, (get32(at) & 0xFC000003u) | (target & 0x03FFFFFCu));
      return REL_LINK_OK;
   }
   case R_PPC_REL24: {
      const int32_t displacement = (int32_t) (target - address);
      if ((displacement & 3) != 0 || displacement < -(1 << 25) ||
          displacement > (1 << 25) - 4) {
         return REL_LINK_BRANCH_RANGE;
      }
      put32(at, (get32(at) & 0xFC000003u) | ((uint32_t) displacement & 0x03FFFFFCu));
      return REL_LINK_OK;
   }
   case R_PPC_ADDR14: {
      if ((target & 3u) != 0 || target > 0xFFFCu) {
         return REL_LINK_BRANCH_RANGE;
      }
      put32(at, (get32(at) & 0xFFFF0003u) | (target & 0x0000FFFCu));
      return REL_LINK_OK;
   }
   case R_PPC_REL14: {
      const int32_t displacement = (int32_t) (target - address);
      if ((displacement & 3) != 0 || displacement < -0x8000 || displacement > 0x7FFCu) {
         return REL_LINK_BRANCH_RANGE;
      }
      put32(at, (get32(at) & 0xFFFF0003u) | ((uint32_t) displacement & 0x0000FFFCu));
      return REL_LINK_OK;
   }
   default:
      return REL_LINK_BAD_RELOCATION;
   }
}

uint32_t
rel_link(rel_module *module, void *image, uint32_t size, void *bss, uint32_t bss_size)
{
   if (!module || !image || size < REL_HEADER_SIZE) {
      return REL_LINK_BAD_HEADER;
   }
   memset(module, 0, sizeof(*module));
   const uint32_t base = (uint32_t) image;
   if ((base & 31u) != 0) {
      return REL_LINK_BAD_HEADER;
   }

   rel_header *header = (rel_header *) image;
   if (header->section_count == 0 || header->section_count > REL_MAX_SECTIONS ||
       header->section_info_offset < REL_HEADER_SIZE ||
       header->section_info_offset + header->section_count * sizeof(rel_section) > size) {
      return REL_LINK_BAD_HEADER;
   }
   if (header->imp_size % sizeof(rel_import) != 0 ||
       header->imp_offset + header->imp_size > size) {
      return REL_LINK_BAD_HEADER;
   }

   const rel_section *sections = (const rel_section *) ((const uint8_t *) image +
                                                        header->section_info_offset);
   loaded_section loaded[REL_MAX_SECTIONS + 1];
   memset(loaded, 0, sizeof(loaded));

   for (uint32_t i = 1; i < header->section_count; i++) {
      const uint32_t offset = sections[i].offset & ~1u;
      const uint32_t length = sections[i].size;
      if (length == 0) {
         continue;
      }
      if (offset == 0 || offset + length > size) {
         return REL_LINK_BAD_SECTION;
      }
      loaded[i].address = base + offset;
      loaded[i].size = length;
   }

   uint32_t bss_index = header->section_count;
   if (header->bss_size) {
      if (!bss || bss_size < header->bss_size || header->bss_align > 31) {
         return REL_LINK_NO_BSS;
      }
      const uint32_t mask = (1u << header->bss_align) - 1u;
      if (((uint32_t) bss & mask) != 0) {
         return REL_LINK_NO_BSS;
      }
      memset(bss, 0, header->bss_size);
      loaded[bss_index].address = (uint32_t) bss;
      loaded[bss_index].size = header->bss_size;
      header->bss_section = (uint8_t) bss_index;
   } else {
      bss_index = 0xFFFFFFFFu; /* no section can match */
   }

   uint32_t records = 0;
   for (uint32_t entry = 0; entry < header->imp_size / sizeof(rel_import); entry++) {
      const rel_import *import = (const rel_import *) ((const uint8_t *) image +
                                                       header->imp_offset +
                                                       entry * sizeof(rel_import));
      if (import->offset + sizeof(uint16_t) > size) {
         return REL_LINK_BAD_IMPORT;
      }
      uint32_t section = 0;
      uint32_t offset = 0;
      const uint8_t *record = (const uint8_t *) image + import->offset;
      for (;;) {
         if ((uint32_t) (record + 8 - (const uint8_t *) image) > size ||
             ++records > REL_MAX_RECORDS) {
            return REL_LINK_BAD_RELOCATION;
         }
         const uint16_t delta = get16(record);
         const uint8_t type = record[2];
         const uint8_t target_section = record[3];
         const uint32_t addend = get32(record + 4);
         record += 8;

         offset += delta;
         if (type == R_RVL_STOP) {
            break;
         }
         if (type == R_RVL_NOP) {
            continue;
         }
         if (type == R_RVL_SECT) {
            section = target_section;
            offset = 0;
            if (section >= header->section_count && section != bss_index) {
               return REL_LINK_BAD_RELOCATION;
            }
            continue;
         }
         if (section == 0 || section >= header->section_count) {
            if (section != bss_index) {
               return REL_LINK_BAD_RELOCATION;
            }
         }

         uint32_t target;
         if (import->module_id == header->id) {
            if (target_section >= header->section_count && target_section != bss_index) {
               return REL_LINK_BAD_RELOCATION;
            }
            if (addend > loaded[target_section].size) {
               return REL_LINK_BAD_RELOCATION;
            }
            target = loaded[target_section].address + addend;
         } else if (import->module_id == 0) {
            target = addend; /* main.dol: the addend is the absolute address */
         } else {
            return REL_LINK_BAD_IMPORT;
         }

         const uint32_t width = (type == R_PPC_ADDR32 || type == R_PPC_ADDR24 ||
                                 type == R_PPC_REL24 || type == R_PPC_ADDR14 ||
                                 type == R_PPC_REL14)
                                   ? 4u
                                   : 2u;
         if (offset + width > loaded[section].size) {
            return REL_LINK_BAD_RELOCATION;
         }
         uint8_t *at = (uint8_t *) (loaded[section].address + offset);
         const uint32_t result = patch(at, target, loaded[section].address + offset, type);
         if (result != REL_LINK_OK) {
            return result;
         }
         module->relocations++;
      }
   }

   DCFlushRange(image, size);
   ICInvalidateRange(image, size);

   module->base = base;
   module->size = size;
   module->section_count = header->section_count;
   if (header->prolog_section && header->prolog_section < header->section_count) {
      module->prolog = loaded[header->prolog_section].address + header->prolog;
   }
   if (header->epilog_section && header->epilog_section < header->section_count) {
      module->epilog = loaded[header->epilog_section].address + header->epilog;
   }
   return REL_LINK_OK;
}
