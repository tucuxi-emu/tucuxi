/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdio.h>

#define MAX_TESTS 256

typedef struct test_entry
{
   const char *name;
   gx_test_fn fn;
} test_entry;

static test_entry s_tests[MAX_TESTS];
static int s_test_count = 0;
static int s_failure_count = 0;

void
gx_test_register(const char *name, gx_test_fn fn)
{
   if (s_test_count >= MAX_TESTS) {
      fprintf(stderr, "test registry full, dropping %s\n", name);
      return;
   }
   s_tests[s_test_count].name = name;
   s_tests[s_test_count].fn = fn;
   s_test_count++;
}

void
gx_test_failure(const char *file, int line, const char *expression)
{
   fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expression);
   s_failure_count++;
}

int
main(void)
{
   for (int i = 0; i < s_test_count; i++) {
      const int before = s_failure_count;
      s_tests[i].fn();
      if (s_failure_count == before) {
         printf("ok   %s\n", s_tests[i].name);
      } else {
         printf("FAIL %s\n", s_tests[i].name);
      }
   }

   printf("\n%d tests, %d failures\n", s_test_count, s_failure_count);
   return s_failure_count ? 1 : 0;
}
