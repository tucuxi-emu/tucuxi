/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file memory.c
 * @brief Guest RAM banks for a Wii U VM host: mapped pages or flat buffers.
 */

#include "vm/memory.h"

#include <malloc.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <coreinit/memorymap.h>

#include "wii/memory.h"

/* Map `size` bytes of fresh, zeroed memory at exactly `virtual_address`.
 * Leaves nothing behind on failure. */
static bool
map_region(uint32_t virtual_address, size_t size, uint8_t **out, void **backing_out)
{
   uint32_t address = OSAllocVirtAddr(virtual_address, (uint32_t) size, OS_PAGE_SIZE);
   if (address != virtual_address) {
      if (address) {
         OSFreeVirtAddr(address, (uint32_t) size);
      }
      return false;
   }

   void *backing = memalign(OS_PAGE_SIZE, size);
   if (!backing) {
      OSFreeVirtAddr(address, (uint32_t) size);
      return false;
   }
   memset(backing, 0, size);

   for (size_t offset = 0; offset < size; offset += OS_PAGE_SIZE) {
      uint32_t physical = OSEffectiveToPhysical((uint32_t) ((uint8_t *) backing + offset));
      if (!OSMapMemory(address + (uint32_t) offset, physical, OS_PAGE_SIZE,
                       OS_MAP_MEMORY_READ_WRITE)) {
         for (size_t undo = 0; undo < offset; undo += OS_PAGE_SIZE) {
            OSUnmapMemory(address + (uint32_t) undo, OS_PAGE_SIZE);
         }
         OSFreeVirtAddr(address, (uint32_t) size);
         free(backing);
         return false;
      }
   }

   *out = (uint8_t *) (uintptr_t) address;
   *backing_out = backing;
   return true;
}

static void
unmap_region(uint32_t virtual_address, size_t size, void *backing)
{
   for (size_t offset = 0; offset < size; offset += OS_PAGE_SIZE) {
      OSUnmapMemory(virtual_address + (uint32_t) offset, OS_PAGE_SIZE);
   }
   OSFreeVirtAddr(virtual_address, (uint32_t) size);
   free(backing);
}

bool
vm_memory_init(vm_memory *memory)
{
   memset(memory, 0, sizeof(*memory));

   if (map_region(VM_MEM1_VA, WII_MEM1_SIZE, &memory->mem1, &memory->backing1)) {
      if (map_region(VM_MEM2_VA, WII_MEM2_SIZE, &memory->mem2, &memory->backing2)) {
         memory->mapped = true;
         return true;
      }
      unmap_region(VM_MEM1_VA, WII_MEM1_SIZE, memory->backing1);
      memory->mem1 = NULL;
      memory->backing1 = NULL;
   }

   /* Fallback: flat buffers. The interpreter never dereferences guest
    * addresses directly, so this is functionally identical, just slower. */
   memory->mem1 = memalign(OS_PAGE_SIZE, WII_MEM1_SIZE);
   memory->mem2 = memalign(OS_PAGE_SIZE, WII_MEM2_SIZE);
   if (!memory->mem1 || !memory->mem2) {
      free(memory->mem1);
      free(memory->mem2);
      memory->mem1 = NULL;
      memory->mem2 = NULL;
      return false;
   }
   memset(memory->mem1, 0, WII_MEM1_SIZE);
   memset(memory->mem2, 0, WII_MEM2_SIZE);
   memory->mapped = false;
   return true;
}

void
vm_memory_destroy(vm_memory *memory)
{
   if (memory->mapped) {
      unmap_region(VM_MEM1_VA, WII_MEM1_SIZE, memory->backing1);
      unmap_region(VM_MEM2_VA, WII_MEM2_SIZE, memory->backing2);
   } else {
      free(memory->mem1);
      free(memory->mem2);
   }
   memset(memory, 0, sizeof(*memory));
}
