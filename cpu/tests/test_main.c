/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdio.h>
#include <string.h>

#define MAX_TESTS 1024

typedef struct test_entry
{
   const char *name;
   wii_test_fn fn;
} test_entry;

static test_entry s_tests[MAX_TESTS];
static int s_test_count = 0;
static int s_failure_count = 0;

void
wii_test_register(const char *name, wii_test_fn fn)
{
   if (s_test_count >= MAX_TESTS) {
      /* A dropped test must fail the run, not vanish. */
      fprintf(stderr, "test registry full, dropping %s\n", name);
      s_failure_count++;
      return;
   }
   s_tests[s_test_count].name = name;
   s_tests[s_test_count].fn = fn;
   s_test_count++;
}

void
wii_test_failure(const char *file, int line, const char *expression)
{
   fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expression);
   s_failure_count++;
}

void
wii_test_check_u32(const char *file,
                   int line,
                   const char *expression,
                   uint32_t actual,
                   uint32_t expected)
{
   if (actual != expected) {
      fprintf(stderr, "FAIL %s:%d: %s == 0x%08X, expected 0x%08X\n",
              file, line, expression, actual, expected);
      s_failure_count++;
   }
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
