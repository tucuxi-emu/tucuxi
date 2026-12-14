/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <stdint.h>

typedef void (*gx_test_fn)(void);

void
gx_test_register(const char *name, gx_test_fn fn);

void
gx_test_failure(const char *file, int line, const char *expression);

#define GX_TEST(name)                                                        \
   static void name(void);                                                   \
   __attribute__((constructor)) static void gx_register_##name(void)         \
   {                                                                         \
      gx_test_register(#name, name);                                         \
   }                                                                         \
   static void name(void)

#define GX_CHECK(expression)                                                 \
   do {                                                                      \
      if (!(expression)) {                                                    \
         gx_test_failure(__FILE__, __LINE__, #expression);                   \
      }                                                                      \
   } while (0)
