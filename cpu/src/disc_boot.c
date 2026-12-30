/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file disc_boot.c
 * @brief Start the game on a disc, as the System Menu does.
 *
 * The apploader gives three functions: one to start it, one that is called
 * until there is nothing more to load, and one that gives the game's entry
 * point (WiiBrew "Apploader"; YAGCD, chapter 13).
 */

#include "wii/disc_boot.h"

#include <stdlib.h>

#include "wii/boot.h"
#include "wii/cpu.h"

#define APPLOADER_OFFSET 0x2440u
#define APPLOADER_HEADER 0x20u
#define APPLOADER_ADDRESS 0x81200000u
/* What the loader is given, after the room it has. */
#define SCRATCH 0x81300000u
#define REPORT (SCRATCH + 0x00u)   /* its printf: returns at once */
#define FINISHED (SCRATCH + 0x04u) /* where its functions return to */
#define VALUES (SCRATCH + 0x10u)   /* the three words they give */
#define FUNCTIONS 0x80004000u
#define STACK 0x816FFFF0u

#define INSTRUCTION_BLR 0x4E800020u
#define INSTRUCTION_SC 0x44000002u
#define INSTRUCTION_RFI 0x4C000064u

/* One call, and all of its parts, is a matter of thousands. */
#define MAX_STEPS 20000000u
#define MAX_PARTS 4096u
#define CHUNK 0x10000u

static bool
load(wii_memory *memory, wii_disc_partition *partition, uint64_t offset, uint32_t address,
     uint32_t size)
{
   if (size == 0) {
      return true;
   }
   uint8_t *chunk = wii_mem_is_mapped(memory, address, size) ? malloc(CHUNK) : NULL;
   bool ok = chunk != NULL;
   for (uint32_t done = 0; ok && done < size;) {
      const uint32_t now = size - done < CHUNK ? size - done : CHUNK;
      ok = wii_disc_partition_read(partition, offset + done, chunk, now) &&
           wii_mem_write_bytes(memory, address + done, chunk, now);
      done += now;
   }
   free(chunk);
   return ok;
}

/* Call a function of the loader's; its arguments are in the registers. */
static bool
call(wii_cpu *cpu, uint32_t function)
{
   cpu->halt = WII_HALT_NONE;
   cpu->pc = function;
   cpu->lr = FINISHED;
   cpu->gpr[1] = STACK;
   return wii_cpu_run(cpu, MAX_STEPS) == WII_HALT_SC;
}

/* Call it with the addresses of the three words, and read them. */
static bool
call_for_values(wii_cpu *cpu, uint32_t function, uint32_t at, uint32_t values[3])
{
   for (unsigned i = 0; i < 3u; i++) {
      cpu->gpr[3 + i] = at + i * 4u;
   }
   bool ok = call(cpu, function);
   for (unsigned i = 0; ok && i < 3u; i++) {
      ok = wii_mem_read(cpu->memory, at + i * 4u, 4, &values[i]);
   }
   return ok;
}

static bool
prepare_memory(wii_memory *memory, const wii_disc *disc, const wii_disc_info *info,
               const wii_disc_partition *partition)
{
   uint8_t header[0x20];
   /* On top of what every program finds: values the System Menu and IOS leave
    * for a disc (WiiBrew "Memory map", Dolphin's Boot_BS2Emu.cpp). */
   const struct
   {
      uint32_t address;
      uint32_t value;
   } words[] = {
      { 0x80000030u, 0u },         /* the loader and the game set the arena */
      { 0x80000038u, 0u },         /* the loader sets the file table */
      { 0x8000003Cu, 0u },
      { 0x800000CCu, info->region == 2u ? 1u : 0u }, /* TV: PAL or NTSC */
      { 0x800000E4u, 0x8008F7B8u },
      { 0x800000F0u, WII_MEM1_SIZE },
      { 0x800000F4u, 0x8179B500u },
      { 0x8000310Cu, 0u },
      { 0x800030D8u, 0xFFFFFFFFu },
      { 0x80003194u, 0u },         /* the partition's type and place */
      { 0x80003198u, (uint32_t) (partition->offset >> 2) },
      { 0x80000300u, INSTRUCTION_RFI }, /* until the game has handlers */
      { 0x80000800u, INSTRUCTION_RFI },
      { 0x80000C00u, INSTRUCTION_RFI },
      { REPORT, INSTRUCTION_BLR },
      { FINISHED, INSTRUCTION_SC },
   };
   bool ok = wii_init_boot_info(memory, info->id) &&
             wii_disc_read(disc, 0, header, sizeof(header)) &&
             wii_mem_write_bytes(memory, WII_MEM1_BASE, header, sizeof(header)) &&
             wii_mem_write_bytes(memory, 0x80003180u, header, 4);
   for (size_t i = 0; ok && i < sizeof(words) / sizeof(words[0]); i++) {
      ok = wii_mem_write(memory, words[i].address, 4, words[i].value);
   }
   return ok;
}

static bool
run_apploader(wii_cpu *cpu, wii_disc_partition *partition, uint32_t *entry)
{
   uint8_t header[APPLOADER_HEADER];
   uint32_t words[3];
   uint32_t functions[3];
   if (!wii_disc_partition_read(partition, APPLOADER_OFFSET, header, sizeof(header))) {
      return false;
   }
   for (unsigned i = 0; i < 3u; i++) { /* entry, size, size of the rest */
      const uint8_t *p = header + 0x10u + i * 4u;
      words[i] = (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
   }
   const uint32_t room = SCRATCH - APPLOADER_ADDRESS;
   if (words[1] > room || words[2] > room - words[1] ||
       !load(cpu->memory, partition, APPLOADER_OFFSET + APPLOADER_HEADER, APPLOADER_ADDRESS,
             words[1] + words[2]) ||
       !call_for_values(cpu, words[0], FUNCTIONS, functions)) {
      return false;
   }
   cpu->gpr[3] = REPORT;
   if (!call(cpu, functions[0])) {
      return false;
   }
   for (unsigned part = 0;; part++) {
      uint32_t values[3]; /* address, size, offset in words */
      if (part >= MAX_PARTS || !call_for_values(cpu, functions[1], VALUES, values)) {
         return false;
      }
      if (cpu->gpr[3] == 0) {
         break;
      }
      if (!load(cpu->memory, partition, (uint64_t) values[2] << 2, values[0], values[1])) {
         return false;
      }
   }
   if (!call(cpu, functions[2])) {
      return false;
   }
   *entry = cpu->gpr[3];
   return *entry != 0 && wii_mem_is_mapped(cpu->memory, *entry, 4);
}

wii_disc_result
wii_disc_boot(wii_memory *memory, const wii_disc *disc, const wii_disc_info *info,
              wii_disc_partition *partition, uint32_t *entry)
{
   if (!prepare_memory(memory, disc, info, partition)) {
      return WII_DISC_BAD_LOADER;
   }
   wii_cpu *cpu = malloc(sizeof(*cpu));
   if (!cpu) {
      return WII_DISC_NO_MEMORY;
   }
   wii_cpu_init(cpu, memory, APPLOADER_ADDRESS);
   const bool ok = run_apploader(cpu, partition, entry);
   free(cpu);
   return ok ? WII_DISC_OK : WII_DISC_BAD_LOADER;
}
