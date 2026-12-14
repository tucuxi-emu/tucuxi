#include <stdint.h>
#include <stdlib.h>

/**
 * A simple memory utility file for the virtual machine
 */
#define VM_MEM1_VA 0xA0000000u
#define VM_MEM2_VA 0xA2000000u

typedef struct vm_memory {
   uint8_t *mem1;
   uint8_t *mem2;
   void *backing1;
   void *backing2;
   bool mapped;
} vm_memory;

static bool
map_region(uint32_t virtual_address, size_t size, uint8_t **out, void **backing_out);

static bool
map_region(uint32_t virtual_address, size_t size, uint8_t **out, void **backing_out);

static void
unmap_region(uint32_t virtual_address, size_t size, void *backing);

static bool
vm_memory_init(vm_memory *memory);

static void
vm_memory_destroy(vm_memory *memory);
