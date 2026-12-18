/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/boot.h"

#include <string.h>

/* Top of the fixture arena: MEM1 end minus the IPC/EXI scratch area. */
#define WII_ARENA_HIGH 0x817FEC60u

static bool
write8(wii_memory *memory, uint32_t address, uint8_t value)
{
   return wii_mem_write(memory, address, 1, value);
}

static bool
write16(wii_memory *memory, uint32_t address, uint16_t value)
{
   return wii_mem_write(memory, address, 2, value);
}

static bool
write32(wii_memory *memory, uint32_t address, uint32_t value)
{
   return wii_mem_write(memory, address, 4, value);
}

bool
wii_init_boot_info(wii_memory *memory, const char *game_id)
{
   char id[4] = { 'T', 'E', 'S', 'T' };
   static const struct boot_word
   {
      uint32_t address;
      uint32_t value;
   } words[] = {
      { 0x80000018u, 0x5D1C9EA3u }, /* Wii disc magic */
      { 0x80000020u, 0x0D15EA5Eu }, /* Standard boot code */
      { 0x80000024u, 1u },          /* Apploader version */
      { 0x80000028u, WII_MEM1_SIZE },
      { 0x8000002Cu, 0x23u },       /* Board model */
      { 0x80000030u, 0x80004000u }, /* Arena low */
      { 0x80000034u, WII_ARENA_HIGH }, /* Arena high */
      { 0x80000038u, WII_ARENA_HIGH }, /* FST start */
      { 0x8000003Cu, 0x1394u },     /* FST size */
      { 0x800000F8u, 0x0E7BE2C0u }, /* 243 MHz bus clock */
      { 0x800000FCu, 0x2B73A840u }, /* 729 MHz core clock */
      { 0x80003100u, WII_MEM1_SIZE },
      { 0x80003104u, WII_MEM1_SIZE },
      { 0x8000310Cu, 0x80004000u },
      { 0x80003110u, WII_ARENA_HIGH },
      { 0x80003118u, WII_MEM2_SIZE },
      { 0x8000311Cu, WII_MEM2_SIZE },
      { 0x80003120u, 0x93400000u },
      { 0x80003124u, 0x90000800u },
      { 0x80003128u, 0x933E0000u },
      { 0x80003130u, 0x933E0000u },
      { 0x80003134u, 0x93400000u },
      { 0x80003138u, 0x11u },       /* Hollywood version */
      { 0x80003140u, 0x00090204u }, /* IOS version */
      { 0x80003188u, 0x00090204u }, /* IOS the title was launched for */
      { 0x80003144u, 0u },          /* IOS build date */
      { 0x80003148u, 0x93600000u },
      { 0x8000314Cu, 0x93620000u },
   };

   if (!memory || memory->mem1_size < 0x3200u) {
      return false;
   }

   if (game_id) {
      for (unsigned i = 0; i < 4 && game_id[i]; i++) {
         id[i] = game_id[i];
      }
   }

   if (!wii_mem_write_bytes(memory, WII_MEM1_BASE, id, sizeof(id))) {
      return false;
   }

   for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
      if (!write32(memory, words[i].address, words[i].value)) {
         return false;
      }
   }

   if (!write16(memory, 0x80000004u, 0x3031u) ||  /* Maker "01" */
       !write8(memory, 0x80000006u, 0) ||         /* Disc number */
       !write8(memory, 0x80000007u, 0) ||         /* Disc version */
       !write8(memory, 0x8000315Cu, 0x80u) ||     /* Loaded by boot program */
       !write8(memory, 0x8000315Du, 0x80u) ||     /* Legacy DI enabled */
       !write16(memory, 0x8000315Eu, 0x0113u) ||  /* Devkit boot version */
       !write8(memory, 0x80003184u, 0x80u)) {     /* Application type: disc */
      return false;
   }

   return true;
}

bool
wii_boot_set_ios(wii_memory *memory, uint32_t number, uint16_t revision)
{
   const uint32_t version = (number << 16) | revision;

   return memory && write32(memory, 0x80003140u, version) &&
          write32(memory, 0x80003188u, version);
}

bool
wii_boot_set_arena(wii_memory *memory, uint32_t low, uint32_t high)
{
   return memory && write32(memory, 0x80000030u, low) &&
          write32(memory, 0x80000034u, high) && write32(memory, 0x8000310Cu, low) &&
          write32(memory, 0x80003110u, high);
}

bool
wii_boot_set_arena_above_image(wii_memory *memory, const wii_image_info *info)
{
   if (memory == NULL || info == NULL) {
      return false;
   }

   uint32_t low = info->text_max;
   if (info->data_max > low) {
      low = info->data_max;
   }
   if (info->bss_address != 0u && info->bss_size != 0u) {
      const uint32_t bss_end = info->bss_address + info->bss_size;
      if (bss_end > low) {
         low = bss_end;
      }
   }

   /* libogc's heaps and stacks are 32-byte aligned. */
   low = (low + 31u) & ~31u;

   return wii_boot_set_arena(memory, low, WII_ARENA_HIGH);
}
