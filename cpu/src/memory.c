/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/memory.h"

#include <string.h>

#include "wii/pipe.h"

static bool
find_ram(wii_memory *memory,
         uint32_t address,
         size_t size,
         uint8_t **out)
{
   const uint64_t end = (uint64_t) address + size;

   /* Low physical aliases used during early boot and by exception vectors. */
   if (end <= memory->mem1_size) {
      *out = memory->mem1 + address;
      return true;
   }

   if (address >= 0x10000000u &&
       end <= 0x10000000u + memory->mem2_size) {
      *out = memory->mem2 + (address - 0x10000000u);
      return true;
   }

   if (address >= WII_MEM1_BASE &&
       end <= (uint64_t) WII_MEM1_BASE + memory->mem1_size) {
      *out = memory->mem1 + (address - WII_MEM1_BASE);
      return true;
   }

   if (address >= WII_MEM1_UNC_BASE &&
       end <= (uint64_t) WII_MEM1_UNC_BASE + memory->mem1_size) {
      *out = memory->mem1 + (address - WII_MEM1_UNC_BASE);
      return true;
   }

   if (address >= WII_MEM2_BASE &&
       end <= (uint64_t) WII_MEM2_BASE + memory->mem2_size) {
      *out = memory->mem2 + (address - WII_MEM2_BASE);
      return true;
   }

   if (address >= WII_MEM2_UNC_BASE &&
       end <= (uint64_t) WII_MEM2_UNC_BASE + memory->mem2_size) {
      *out = memory->mem2 + (address - WII_MEM2_UNC_BASE);
      return true;
   }

   if (memory->locked_cache_enabled && address >= WII_LOCKED_CACHE_BASE &&
       end <= (uint64_t) WII_LOCKED_CACHE_BASE + WII_LOCKED_CACHE_SIZE) {
      *out = memory->locked_cache + (address - WII_LOCKED_CACHE_BASE);
      return true;
   }

   return false;
}

static bool
find_mmio(uint32_t address, size_t size)
{
   const uint64_t end = (uint64_t) address + size;

   return (address >= WII_MMIO_BROADWAY &&
           end <= (uint64_t) WII_MMIO_BROADWAY + WII_MMIO_BROADWAY_SIZE) ||
          (address >= WII_MMIO_HOLLYWOOD &&
           end <= (uint64_t) WII_MMIO_HOLLYWOOD + WII_MMIO_SIZE) ||
          (address >= WII_MMIO_HOLLYWOOD_ALT &&
           end <= (uint64_t) WII_MMIO_HOLLYWOOD_ALT + WII_MMIO_SIZE);
}

bool
wii_memory_init(wii_memory *memory,
                uint8_t *mem1,
                size_t mem1_size,
                uint8_t *mem2,
                size_t mem2_size)
{
   if (!memory || !mem1 || !mem2) {
      return false;
   }
   if (mem1_size == 0 || mem1_size > WII_MEM1_SIZE) {
      return false;
   }
   if (mem2_size == 0 || mem2_size > WII_MEM2_SIZE) {
      return false;
   }

   memory->mem1 = mem1;
   memory->mem1_size = mem1_size;
   memory->mem2 = mem2;
   memory->mem2_size = mem2_size;
   memory->mmio = NULL;
   memory->mmio_ctx = NULL;
   memory->pipe = NULL;
   memory->permissive_mmio = false;
   memory->locked_cache_enabled = false;
   memset(memory->locked_cache, 0, sizeof(memory->locked_cache));
   memory->epoch = 1;
   memset(memory->written, 0, sizeof(memory->written));
   return true;
}

uint32_t
wii_mem_next_epoch(wii_memory *memory)
{
   return memory->epoch++;
}

bool
wii_mem_written_since(const wii_memory *memory, uint32_t address, uint32_t size, uint32_t epoch)
{
   const uint32_t first = wii_mem_page(address);
   const uint32_t last = size ? wii_mem_page(address + size - 1u) : first;
   if (first == WII_MEM_PAGES || last == WII_MEM_PAGES || last < first) {
      return true;
   }
   for (uint32_t page = first; page <= last; page++) {
      /* The difference, so that the count may wrap. */
      if ((int32_t) (memory->written[page] - epoch) > 0) {
         return true;
      }
   }
   return false;
}

bool
wii_mem_read(wii_memory *memory, uint32_t address, unsigned size, uint32_t *value)
{
   uint8_t *ptr;

   if (!memory || !value || (size != 1 && size != 2 && size != 4)) {
      return false;
   }

   ptr = wii_mem_ram(memory, address, size);
   if (ptr || find_ram(memory, address, size, &ptr)) {
      *value = wii_mem_load_be(ptr, size);
      return true;
   }

   if (find_mmio(address, size) && memory->mmio) {
      uint32_t result = 0;
      if (!memory->mmio(memory->mmio_ctx, address, size, false, &result)) {
         if (memory->permissive_mmio) {
            *value = 0;
            return true;
         }
         return false;
      }
      *value = result;
      return true;
   }

   return false;
}

bool
wii_mem_write(wii_memory *memory, uint32_t address, unsigned size, uint32_t value)
{
   uint8_t *ptr;

   if (!memory || (size != 1 && size != 2 && size != 4)) {
      return false;
   }

   ptr = wii_mem_ram(memory, address, size);
   if (!ptr && wii_pipe_write(memory, address, size, value)) {
      return true;
   }
   if (ptr || find_ram(memory, address, size, &ptr)) {
      wii_mem_store_be(ptr, size, value);
      return true;
   }

   if (find_mmio(address, size) && memory->mmio) {
      if (memory->mmio(memory->mmio_ctx, address, size, true, &value)) {
         return true;
      }
      return memory->permissive_mmio;
   }

   return false;
}

uint8_t *
wii_mem_host(wii_memory *memory, uint32_t address, size_t size)
{
   uint8_t *host = NULL;

   return memory && find_ram(memory, address, size, &host) ? host : NULL;
}

bool
wii_mem_read_bytes(wii_memory *memory, uint32_t address, void *dst, size_t size)
{
   uint8_t *out = dst;

   if (!memory || (!dst && size != 0)) {
      return false;
   }

   const uint8_t *host = size ? wii_mem_host(memory, address, size) : NULL;
   if (host) {
      memmove(dst, host, size);
      return true;
   }

   /* Registers, and ranges that are only partly mapped. */
   for (size_t i = 0; i < size; i++) {
      uint32_t byte;
      if (!wii_mem_read(memory, address + (uint32_t) i, 1, &byte)) {
         return false;
      }
      out[i] = (uint8_t) byte;
   }
   return true;
}

bool
wii_mem_write_bytes(wii_memory *memory, uint32_t address, const void *src, size_t size)
{
   const uint8_t *in = src;

   if (!memory || (!src && size != 0)) {
      return false;
   }

   uint8_t *host = size ? wii_mem_host(memory, address, size) : NULL;
   if (host) {
      memmove(host, src, size);
      wii_mem_note_write(memory, address, (uint32_t) size);
      return true;
   }

   for (size_t i = 0; i < size; i++) {
      if (!wii_mem_write(memory, address + (uint32_t) i, 1, in[i])) {
         return false;
      }
   }
   wii_mem_note_write(memory, address, (uint32_t) size);
   return true;
}

bool
wii_mem_zero(wii_memory *memory, uint32_t address, size_t size)
{
   if (!memory) {
      return false;
   }

   uint8_t *host = size ? wii_mem_host(memory, address, size) : NULL;
   if (host) {
      memset(host, 0, size);
      wii_mem_note_write(memory, address, (uint32_t) size);
      return true;
   }

   for (size_t i = 0; i < size; i++) {
      if (!wii_mem_write(memory, address + (uint32_t) i, 1, 0)) {
         return false;
      }
   }
   wii_mem_note_write(memory, address, (uint32_t) size);
   return true;
}

bool
wii_mem_is_mapped(const wii_memory *memory, uint32_t address, size_t size)
{
   uint8_t *unused;

   if (!memory) {
      return false;
   }

   if (find_ram((wii_memory *) memory, address, size, &unused)) {
      return true;
   }

   return memory->mmio && find_mmio(address, size);
}
