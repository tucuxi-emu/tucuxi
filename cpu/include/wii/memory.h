/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file memory.h
 * @brief Guest address space, RAM aliases and MMIO dispatch.
 *
 * @defgroup wii_memory Guest memory
 * @{
 *
 * The guest sees the Wii memory map:
 *
 *   0x80000000  24 MiB  MEM1 cached      (same bytes as 0xC0000000)
 *   0xC0000000  24 MiB  MEM1 uncached
 *   0x90000000  64 MiB  MEM2 cached      (same bytes as 0xD0000000)
 *   0xD0000000  64 MiB  MEM2 uncached
 *   0xCC000000  64 KiB  Broadway MMIO (CP, VI, PI, DSP, GX pipe)
 *   0xCD000000  32 KiB  Hollywood MMIO
 *   0xCD800000  16 B    IPC registers
 *
 * On the host, MEM1 and MEM2 are flat buffers. On Wii U the same interface will
 * be backed by OSMapMemory pages; addresses remain guest addresses.
 */

#pragma once

#include "wii/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Guest base of cached MEM1. */
#define WII_MEM1_BASE        0x80000000u
/** @brief Size of Wii MEM1 in bytes. */
#define WII_MEM1_SIZE        (24u * 1024u * 1024u)
/** @brief Guest base of the uncached MEM1 alias. */
#define WII_MEM1_UNC_BASE    0xC0000000u
/** @brief Guest base of cached MEM2. */
#define WII_MEM2_BASE        0x90000000u
/** @brief Size of Wii MEM2 in bytes. */
#define WII_MEM2_SIZE        (64u * 1024u * 1024u)
/** @brief Guest base of the uncached MEM2 alias. */
#define WII_MEM2_UNC_BASE    0xD0000000u
/** @brief Address of Broadway's locked cache while HID2[LCE] is set. */
#define WII_LOCKED_CACHE_BASE 0xE0000000u
/** @brief Size of the locked cache: half the 32 KB L1 data cache. */
#define WII_LOCKED_CACHE_SIZE 0x4000u
/** @brief Guest base of the Broadway hardware register block. */
#define WII_MMIO_BROADWAY    0xCC000000u
/** @brief Guest base of the Hollywood hardware register block. */
#define WII_MMIO_HOLLYWOOD   0xCD000000u
/** @brief Size of each Hollywood/Broadway register block. */
/** @brief Size of the Broadway MMIO block; covers the GX pipe at 0xCC008000. */
#define WII_MMIO_BROADWAY_SIZE 0x10000u
/** @brief Size of the Hollywood MMIO block. */
#define WII_MMIO_SIZE        0x8000u
/** @brief Guest base of the Hollywood block's 0x0D800000 alias (IPC, GPIO and
 * the other Starlet-side registers); WII_MMIO_SIZE long. */
#define WII_MMIO_HOLLYWOOD_ALT 0xCD800000u
/** @brief Guest base of the IPC doorbell registers. */
#define WII_MMIO_IPC         0xCD800000u
/** @brief Size of the IPC register block. */
#define WII_MMIO_IPC_SIZE    0x10u
/** @brief Guest base of the Hollywood GPIO registers (video encoder I2C). */
#define WII_MMIO_GPIO        0xCD8000C0u
/** @brief Size of the GPIO register block. */
#define WII_MMIO_GPIO_SIZE   0x40u

/** @brief Opaque guest memory object; see ::wii_memory. */
typedef struct wii_memory wii_memory;

/**
 * @brief MMIO access hook.
 *
 * `value` is in host order: on a read the hook writes it, on a write it holds
 * the value being written. Returning false faults the guest access.
 *
 * @param ctx      Caller context.
 * @param address  Guest address of the access.
 * @param size     Access size in bytes.
 * @param write    True for a write, false for a read.
 * @param value    Value to read or write.
 *
 * @return true if the access was handled, false to fault it.
 */
typedef bool (*wii_mmio_fn)(void *ctx,
                            uint32_t address,
                            unsigned size,
                            bool write,
                            uint32_t *value);

/** @brief Guest RAM and the optional MMIO dispatcher. */
struct wii_memory
{
   /** MEM1 backing buffer; must stay alive for the lifetime of the object. */
   uint8_t *mem1;
   /** Usable size of MEM1 in bytes (24 MiB on real hardware). */
   size_t mem1_size;
   /** MEM2 backing buffer; must stay alive for the lifetime of the object. */
   uint8_t *mem2;
   /** Usable size of MEM2 in bytes (64 MiB on real hardware). */
   size_t mem2_size;
   /** Optional MMIO hook, or NULL if MMIO should fault. */
   wii_mmio_fn mmio;
   /** Opaque context passed to @ref mmio. */
   void *mmio_ctx;
   /** If true, unhandled MMIO reads return 0 and writes are ignored. */
   bool permissive_mmio;
   /** True after a device register was read or written and before the device
    *  tick has run, see ::wii_memory_take_mmio_event. */
   bool mmio_pending;
   /** True while the CPU has the locked cache enabled (HID2[LCE]): then
    *  ::locked_cache is mapped at ::WII_LOCKED_CACHE_BASE. */
   bool locked_cache_enabled;
   /** Locked cache contents. It belongs to the CPU, but every guest access
    *  (interpreted or recompiled) reaches memory through this map. */
   uint8_t locked_cache[WII_LOCKED_CACHE_SIZE];
};

/**
 * @brief Initialise a guest address space around caller-owned buffers.
 *
 * @param memory    Object to initialise.
 * @param mem1      MEM1 backing buffer.
 * @param mem1_size Usable MEM1 size, at most ::WII_MEM1_SIZE.
 * @param mem2      MEM2 backing buffer.
 * @param mem2_size Usable MEM2 size, at most ::WII_MEM2_SIZE.
 *
 * @return true on success, false for NULL buffers or out-of-range sizes.
 */
bool
wii_memory_init(wii_memory *memory,
                uint8_t *mem1,
                size_t mem1_size,
                uint8_t *mem2,
                size_t mem2_size);

/**
 * @brief Read 1, 2 or 4 bytes from guest memory.
 *
 * @param memory  Guest address space.
 * @param address Guest address.
 * @param size    Access size in bytes.
 * @param[out] value Receives the value in host order.
 *
 * @return true on success, false if unmapped or the size is unsupported.
 */
bool
wii_mem_read(wii_memory *memory, uint32_t address, unsigned size, uint32_t *value);

/**
 * @brief Write 1, 2 or 4 bytes to guest memory.
 *
 * @param memory  Guest address space.
 * @param address Guest address.
 * @param size    Access size in bytes.
 * @param value   Value in host order.
 *
 * @return true on success, false if unmapped or the size is unsupported.
 */
bool
wii_mem_write(wii_memory *memory, uint32_t address, unsigned size, uint32_t value);

/**
 * @brief Copy a byte range out of guest memory.
 *
 * @param memory  Guest address space.
 * @param address Guest start address.
 * @param[out] dst Host destination buffer.
 * @param size    Number of bytes to copy.
 *
 * @return true if the whole range was readable.
 */
/** @brief Consume the pending-MMIO event flag.
 *
 * A read or write that reached the device hook raises the flag; the CPU takes
 * it once per step so the device tick runs before the next instruction. Taking
 * it clears it, so the tick runs once per group of device accesses.
 *
 * @return true if a device access happened since the last take.
 */
bool wii_memory_take_mmio_event(wii_memory *memory);

bool
wii_mem_read_bytes(wii_memory *memory, uint32_t address, void *dst, size_t size);

/**
 * @brief Copy a byte range into guest memory.
 *
 * @param memory  Guest address space.
 * @param address Guest start address.
 * @param src     Host source buffer.
 * @param size    Number of bytes to copy.
 *
 * @return true if the whole range was writable.
 */
bool
wii_mem_write_bytes(wii_memory *memory, uint32_t address, const void *src, size_t size);

/**
 * @brief Zero a byte range in guest memory.
 *
 * @param memory  Guest address space.
 * @param address Guest start address.
 * @param size    Number of bytes to zero.
 *
 * @return true if the whole range was writable.
 */
bool
wii_mem_zero(wii_memory *memory, uint32_t address, size_t size);

/**
 * @brief Test whether a range is backed by RAM or an MMIO hook.
 *
 * @param memory  Guest address space.
 * @param address Guest start address.
 * @param size    Range size in bytes.
 *
 * @return true if the range is mapped.
 */
bool
wii_mem_is_mapped(const wii_memory *memory, uint32_t address, size_t size);

#ifdef __cplusplus
}
#endif

/** @} */
