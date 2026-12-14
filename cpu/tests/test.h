/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <stdint.h>

typedef void (*wii_test_fn)(void);

void
wii_test_register(const char *name, wii_test_fn fn);

void
wii_test_failure(const char *file, int line, const char *expression);

void
wii_test_check_u32(const char *file,
                   int line,
                   const char *expression,
                   uint32_t actual,
                   uint32_t expected);

#define WII_TEST(name)                                                    \
   static void name(void);                                                \
   __attribute__((constructor)) static void wii_register_##name(void)     \
   {                                                                      \
      wii_test_register(#name, name);                                     \
   }                                                                      \
   static void name(void)

#define WII_CHECK(expression)                                             \
   do {                                                                   \
      if (!(expression)) {                                                \
         wii_test_failure(__FILE__, __LINE__, #expression);               \
      }                                                                   \
   } while (0)

#define WII_CHECK_U32(actual, expected)                                   \
   wii_test_check_u32(__FILE__, __LINE__, #actual, (actual), (expected))
