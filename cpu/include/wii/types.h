/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file types.h
 * @brief Fixed-width types and big-endian access helpers.
 *
 * Guest memory is big-endian on both Wii and Wii U. These helpers convert at
 * the boundary so the rest of the code can work in host order.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief 1 when the host is big-endian, 0 otherwise. */
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define WII_BIG_ENDIAN_HOST 1
#else
#define WII_BIG_ENDIAN_HOST 0
#endif

/** @brief Byte-swap a 16-bit value, or return it unchanged on a big-endian host. */
static inline uint16_t
wii_bswap16(uint16_t value)
{
#if WII_BIG_ENDIAN_HOST
   return value;
#else
   return __builtin_bswap16(value);
#endif
}

/** @brief Byte-swap a 32-bit value, or return it unchanged on a big-endian host. */
static inline uint32_t
wii_bswap32(uint32_t value)
{
#if WII_BIG_ENDIAN_HOST
   return value;
#else
   return __builtin_bswap32(value);
#endif
}

/** @brief Load a big-endian 16-bit value from unaligned memory. */
static inline uint16_t
wii_load_be16(const void *ptr)
{
   uint16_t value;
   __builtin_memcpy(&value, ptr, sizeof(value));
   return wii_bswap16(value);
}

/** @brief Load a big-endian 32-bit value from unaligned memory. */
static inline uint32_t
wii_load_be32(const void *ptr)
{
   uint32_t value;
   __builtin_memcpy(&value, ptr, sizeof(value));
   return wii_bswap32(value);
}

/** @brief Store a big-endian 16-bit value to unaligned memory. */
static inline void
wii_store_be16(void *ptr, uint16_t value)
{
   value = wii_bswap16(value);
   __builtin_memcpy(ptr, &value, sizeof(value));
}

/** @brief Store a big-endian 32-bit value to unaligned memory. */
static inline void
wii_store_be32(void *ptr, uint32_t value)
{
   value = wii_bswap32(value);
   __builtin_memcpy(ptr, &value, sizeof(value));
}

/** @brief Number of elements in a fixed-size array. */
#define WII_ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))
