#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define WII_BIG_ENDIAN_HOST 1
#else
#define WII_BIG_ENDIAN_HOST 0
#endif

static inline uint16_t
wii_bswap16(uint16_t value)
{
#if WII_BIG_ENDIAN_HOST
   return value;
#else
   return __builtin_bswap16(value);
#endif
}

static inline uint32_t
wii_bswap32(uint32_t value)
{
#if WII_BIG_ENDIAN_HOST
   return value;
#else
   return __builtin_bswap32(value);
#endif
}

static inline uint16_t
wii_load_be16(const void *ptr)
{
   uint16_t value;
   __builtin_memcpy(&value, ptr, sizeof(value));
   return wii_bswap16(value);
}

static inline uint32_t
wii_load_be32(const void *ptr)
{
   uint32_t value;
   __builtin_memcpy(&value, ptr, sizeof(value));
   return wii_bswap32(value);
}

static inline void
wii_store_be16(void *ptr, uint16_t value)
{
   value = wii_bswap16(value);
   __builtin_memcpy(ptr, &value, sizeof(value));
}

static inline void
wii_store_be32(void *ptr, uint32_t value)
{
   value = wii_bswap32(value);
   __builtin_memcpy(ptr, &value, sizeof(value));
}

#define WII_ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))
