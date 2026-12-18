/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/memory.h"

#include <string.h>

/* True when [address, address + size) lies inside `region` bytes of RAM at
 * `base`, which points at the first byte. The subtraction wraps for addresses
 * below the base, so a single compare rejects them. */
static inline bool
ram_span(uint8_t *at, uint32_t base, size_t region, uint32_t address,
         size_t size, uint8_t **out)
{
   const uint32_t offset = address - base;

   if (offset > region || size > region - offset) {
      return false;
   }
   *out = at + offset;
   return true;
}

static bool
find_ram(wii_memory *memory,
         uint32_t address,
         size_t size,
         uint8_t **out)
{
   /* Guest code and data live in MEM1, so test that one first. */
   if (ram_span(memory->mem1, WII_MEM1_BASE, memory->mem1_size, address, size,
                out)) {
      return true;
   }

   /* Low physical aliases used during early boot and by exception vectors. */
   if (ram_span(memory->mem1, 0u, memory->mem1_size, address, size, out)) {
      return true;
   }

   if (ram_span(memory->mem2, WII_MEM2_BASE, memory->mem2_size, address, size,
                out)) {
      return true;
   }

   if (ram_span(memory->mem2, 0x10000000u, memory->mem2_size, address, size,
                out)) {
      return true;
   }

   if (ram_span(memory->mem1, WII_MEM1_UNC_BASE, memory->mem1_size, address,
                size, out)) {
      return true;
   }

   if (ram_span(memory->mem2, WII_MEM2_UNC_BASE, memory->mem2_size, address,
                size, out)) {
      return true;
   }

   if (memory->locked_cache_enabled &&
       ram_span(memory->locked_cache, WII_LOCKED_CACHE_BASE,
                WII_LOCKED_CACHE_SIZE, address, size, out)) {
      return true;
   }

   return false;
}

/* Big-endian access to host memory. The helpers in wii/types.h are one load or
 * store plus a byte swap, and unaligned addresses stay legal. */
static inline uint32_t
load_be(const uint8_t *ptr, unsigned size)
{
   switch (size) {
   case 1:
      return *ptr;
   case 2:
      return wii_load_be16(ptr);
   default:
      return wii_load_be32(ptr);
   }
}

static inline void
store_be(uint8_t *ptr, unsigned size, uint32_t value)
{
   switch (size) {
   case 1:
      *ptr = (uint8_t) value;
      return;
   case 2:
      wii_store_be16(ptr, (uint16_t) value);
      return;
   default:
      wii_store_be32(ptr, value);
      return;
   }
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
   memory->permissive_mmio = false;
   memory->mmio_pending = false;
   memory->locked_cache_enabled = false;
   memset(memory->locked_cache, 0, sizeof(memory->locked_cache));
   return true;
}

bool
wii_mem_read(wii_memory *memory, uint32_t address, unsigned size, uint32_t *value)
{
   uint8_t *ptr;
   uint32_t result = 0;

   if (!memory || !value || (size != 1 && size != 2 && size != 4)) {
      return false;
   }

   if (find_ram(memory, address, size, &ptr)) {
      *value = load_be(ptr, size);
      return true;
   }

   if (find_mmio(address, size) && memory->mmio) {
      result = 0;
      if (!memory->mmio(memory->mmio_ctx, address, size, false, &result)) {
         if (memory->permissive_mmio) {
            *value = 0;
            return true;
         }
         return false;
      }
      /* A device register was touched; the device tick wants to run before
       * the next instruction retires. */
      memory->mmio_pending = true;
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

   if (find_ram(memory, address, size, &ptr)) {
      store_be(ptr, size, value);
      return true;
   }

   if (find_mmio(address, size) && memory->mmio) {
      if (memory->mmio(memory->mmio_ctx, address, size, true, &value)) {
         memory->mmio_pending = true;
         return true;
      }
      return memory->permissive_mmio;
   }

   return false;
}

bool
wii_mem_read_bytes(wii_memory *memory, uint32_t address, void *dst, size_t size)
{
   uint8_t *out = dst;
   uint8_t *ptr;

   if (!memory || (!dst && size != 0)) {
      return false;
   }

   /* The whole span in one region: one copy instead of one call per byte. */
   if (size != 0 && find_ram(memory, address, size, &ptr)) {
      memcpy(out, ptr, size);
      return true;
   }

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
   uint8_t *ptr;

   if (!memory || (!src && size != 0)) {
      return false;
   }

   if (size != 0 && find_ram(memory, address, size, &ptr)) {
      memcpy(ptr, in, size);
      return true;
   }

   for (size_t i = 0; i < size; i++) {
      if (!wii_mem_write(memory, address + (uint32_t) i, 1, in[i])) {
         return false;
      }
   }
   return true;
}

bool
wii_mem_zero(wii_memory *memory, uint32_t address, size_t size)
{
   uint8_t *ptr;

   if (!memory) {
      return false;
   }

   if (size != 0 && find_ram(memory, address, size, &ptr)) {
      memset(ptr, 0, size);
      return true;
   }

   for (size_t i = 0; i < size; i++) {
      if (!wii_mem_write(memory, address + (uint32_t) i, 1, 0)) {
         return false;
      }
   }
   return true;
}

bool
wii_memory_take_mmio_event(wii_memory *memory)
{
   if (!memory || !memory->mmio_pending) {
      return false;
   }
   memory->mmio_pending = false;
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
