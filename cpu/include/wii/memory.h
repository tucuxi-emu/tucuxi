#pragma once

#include "wii/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Guest physical layout (Wii):
 *
 *   0x80000000  24 MiB  MEM1 cached      (same bytes as 0xC0000000)
 *   0xC0000000  24 MiB  MEM1 uncached
 *   0x90000000  64 MiB  MEM2 cached      (same bytes as 0xD0000000)
 *   0xD0000000  64 MiB  MEM2 uncached
 *   0xCC000000  32 KiB  Broadway MMIO
 *   0xCD000000  32 KiB  Hollywood MMIO (IPC)
 *
 * On the host we back MEM1/MEM2 with flat buffers. On the Wii U the same
 * interface will be backed by OSMapMemory pages; addresses stay guest addresses.
 */

#define WII_MEM1_BASE        0x80000000u
#define WII_MEM1_SIZE        (24u * 1024u * 1024u)
#define WII_MEM1_UNC_BASE    0xC0000000u
#define WII_MEM2_BASE        0x90000000u
#define WII_MEM2_SIZE        (64u * 1024u * 1024u)
#define WII_MEM2_UNC_BASE    0xD0000000u
#define WII_MMIO_BROADWAY    0xCC000000u
#define WII_MMIO_HOLLYWOOD   0xCD000000u
#define WII_MMIO_SIZE        0x8000u
#define WII_MMIO_IPC         0xCD800000u
#define WII_MMIO_IPC_SIZE    0x10u

typedef struct wii_memory wii_memory;

/*
 * MMIO hook. `value` is host-order; on a read the hook fills it, on a write it
 * is the value being written. Returning false faults the access.
 */
typedef bool (*wii_mmio_fn)(void *ctx,
                            uint32_t address,
                            unsigned size,
                            bool write,
                            uint32_t *value);

struct wii_memory
{
   uint8_t *mem1;
   size_t mem1_size;
   uint8_t *mem2;
   size_t mem2_size;

   wii_mmio_fn mmio;
   void *mmio_ctx;
};

/* The buffers must stay alive for the lifetime of the memory object. */
bool
wii_memory_init(wii_memory *memory,
                uint8_t *mem1,
                size_t mem1_size,
                uint8_t *mem2,
                size_t mem2_size);

bool
wii_mem_read(wii_memory *memory, uint32_t address, unsigned size, uint32_t *value);

bool
wii_mem_write(wii_memory *memory, uint32_t address, unsigned size, uint32_t value);

bool
wii_mem_read_bytes(wii_memory *memory, uint32_t address, void *dst, size_t size);

bool
wii_mem_write_bytes(wii_memory *memory, uint32_t address, const void *src, size_t size);

bool
wii_mem_zero(wii_memory *memory, uint32_t address, size_t size);

/* True if [address, address+size) is backed by RAM or an MMIO hook. */
bool
wii_mem_is_mapped(const wii_memory *memory, uint32_t address, size_t size);

#ifdef __cplusplus
}
#endif
