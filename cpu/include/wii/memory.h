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

#include <string.h>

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
/** @brief Pages in which writes are noted: 4 KiB, a few small textures. */
#define WII_MEM_PAGE_SHIFT   12u
/** @brief Number of those pages in MEM1 and MEM2. */
#define WII_MEM_PAGES        ((WII_MEM1_SIZE + WII_MEM2_SIZE) >> WII_MEM_PAGE_SHIFT)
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
   /** Optional direct path for GX pipe writes (wii/pipe.h), or NULL to send
    *  them to ::mmio; not owned. */
   const struct wii_pipe *pipe;
   /** If true, unhandled MMIO reads return 0 and writes are ignored. */
   bool permissive_mmio;
   /** True while the CPU has the locked cache enabled (HID2[LCE]): then
    *  ::locked_cache is mapped at ::WII_LOCKED_CACHE_BASE. */
   bool locked_cache_enabled;
   /** Locked cache contents. It belongs to the CPU, but every guest access
    *  (interpreted or recompiled) reaches memory through this map. */
   uint8_t locked_cache[WII_LOCKED_CACHE_SIZE];
   /** The epoch now (wii_mem_next_epoch()). */
   uint32_t epoch;
   /** For each page of MEM1 and then MEM2, the epoch of its last noted write. */
   uint32_t written[WII_MEM_PAGES];
};

/**
 * @brief The entry of ::wii_memory::written for an address of RAM.
 *
 * @return The page, or #WII_MEM_PAGES for an address outside MEM1 and MEM2.
 */
static inline uint32_t
wii_mem_page(uint32_t address)
{
   /* The cached, uncached and physical addresses differ in the top two bits. */
   const uint32_t physical = address & 0x3FFFFFFFu;
   if (physical < WII_MEM1_SIZE) {
      return physical >> WII_MEM_PAGE_SHIFT;
   }
   const uint32_t offset = physical - (WII_MEM2_BASE & 0x3FFFFFFFu);
   return offset < WII_MEM2_SIZE ? (WII_MEM1_SIZE + offset) >> WII_MEM_PAGE_SHIFT
                                 : WII_MEM_PAGES;
}

/**
 * @brief Note that a range of RAM has new contents.
 *
 * Called for what the guest flushes from its cache (`dcbf`, `dcbst`), which it
 * must do before GX can see it, and for what devices write. A plain store is
 * not noted: that would slow every store down. So a page without a note is
 * very likely, but not certainly, unchanged.
 *
 * @param memory  Guest address space.
 * @param address Start of the range, at any alias.
 * @param size    Bytes; the range must not cross from one bank to another.
 */
static inline void
wii_mem_note_write(wii_memory *memory, uint32_t address, uint32_t size)
{
   const uint32_t last = size ? wii_mem_page(address + size - 1u) : WII_MEM_PAGES;
   if (last == WII_MEM_PAGES) {
      return;
   }
   for (uint32_t page = wii_mem_page(address); page <= last; page++) {
      memory->written[page] = memory->epoch;
   }
}

/**
 * @brief End the current epoch.
 *
 * @return Its number: writes noted from now on are after it.
 */
uint32_t
wii_mem_next_epoch(wii_memory *memory);

/**
 * @brief Whether a write to a range was noted after an epoch.
 *
 * @return true also when the range is not all in MEM1 or all in MEM2: nothing
 *         is known about it then.
 */
bool
wii_mem_written_since(const wii_memory *memory, uint32_t address, uint32_t size, uint32_t epoch);

/**
 * @brief Host address of guest RAM, for the addresses programs use.
 *
 * Covers MEM1 and MEM2 through their cached and uncached windows, which is
 * nearly every access a program makes. NULL says nothing about the others:
 * wii_mem_read() and wii_mem_write() also know the physical addresses, the
 * locked cache and MMIO.
 *
 * @param memory  Guest address space.
 * @param address Guest address.
 * @param size    Bytes that must lie in the same bank.
 */
static inline uint8_t *
wii_mem_ram(const wii_memory *memory, uint32_t address, uint32_t size)
{
   /* 0xC0000000 and 0xD0000000 are the uncached 0x80000000 and 0x90000000. */
   uint32_t offset = (address & ~0x40000000u) - WII_MEM1_BASE;
   if (offset < memory->mem1_size && memory->mem1_size - offset >= size) {
      return memory->mem1 + offset;
   }
   offset -= WII_MEM2_BASE - WII_MEM1_BASE;
   if (offset < memory->mem2_size && memory->mem2_size - offset >= size) {
      return memory->mem2 + offset;
   }
   return NULL;
}

/**
 * @brief wii_mem_ram(), and the locked cache while it is enabled.
 *
 * The SDK's vector code keeps its working set in the locked cache.
 */
static inline uint8_t *
wii_mem_ram_or_cache(wii_memory *memory, uint32_t address, uint32_t size)
{
   uint8_t *ram = wii_mem_ram(memory, address, size);
   const uint32_t offset = address - WII_LOCKED_CACHE_BASE;
   if (!ram && memory->locked_cache_enabled && offset < WII_LOCKED_CACHE_SIZE &&
       WII_LOCKED_CACHE_SIZE - offset >= size) {
      ram = memory->locked_cache + offset;
   }
   return ram;
}

/** @brief Load a big-endian value of 1, 2 or 4 bytes; any alignment. */
static inline uint32_t
wii_mem_load_be(const uint8_t *host, unsigned size)
{
   if (size == 4) {
      uint32_t word;
      memcpy(&word, host, sizeof(word));
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
      word = __builtin_bswap32(word);
#endif
      return word;
   }
   return size == 1 ? host[0] : (uint32_t) host[0] << 8 | host[1];
}

/** @brief Store the low 1, 2 or 4 bytes of a value in big-endian order. */
static inline void
wii_mem_store_be(uint8_t *host, unsigned size, uint32_t value)
{
   if (size == 4) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
      value = __builtin_bswap32(value);
#endif
      memcpy(host, &value, sizeof(value));
   } else if (size == 1) {
      host[0] = (uint8_t) value;
   } else {
      host[0] = (uint8_t) (value >> 8);
      host[1] = (uint8_t) value;
   }
}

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
 * @brief Host address of a guest range that is all in one bank of RAM or in
 *        the enabled locked cache, through any alias.
 *
 * A caller that writes there must call wii_mem_note_write() itself.
 *
 * @return NULL for MMIO, unmapped addresses and ranges that leave the bank.
 */
uint8_t *
wii_mem_host(wii_memory *memory, uint32_t address, size_t size);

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
