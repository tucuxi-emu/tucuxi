/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../source/compat.h"

static compat_list s_list;

/* In the site's format; the values are made up. */
static const char s_sample[] =
   "{\n  \"schema\": 1,\n  \"list\": \"compatibility\",\n  \"count\": 4,\n"
   "  \"extra\": {\"a\": [1, -2.5e+3, true, false, null, {}], \"b\": []},\n"
   "  \"entries\": [\n"
   "    {\"name\": \"Bubble Harbor\", \"type\": \"Homebrew\", \"region\": null,\n"
   "     \"status\": \"Runs\", \"build\": \"0.4.0\", \"speed\": \"96%\",\n"
   "     \"shop_version\": \"v1\", \"slug\": \"bubbleharbor\", \"notes\": \"Plays \\\"well\\\".\"},\n"
   "    {\"name\": \"River Chess (fork)\", \"status\": \"Boots\", \"speed\": \"2\\u201316%\",\n"
   "     \"slug\": null, \"build\": null, \"notes\": \"One\\ntwo \\ud83d\\ude00\"},\n"
   "    {\"name\": \"Card Table\", \"status\": \"Broken\", \"slug\": \"cards\"},\n"
   "    {\"name\": \"Lantern\", \"status\": \"Shines\", \"slug\": \"lantern\"}\n"
   "  ]\n}\n";

static bool
parse(const char *text)
{
   return compat_parse(&s_list, text, strlen(text));
}

WII_TEST(compat_reads_the_sites_list)
{
   WII_CHECK(parse(s_sample));
   WII_CHECK_U32((uint32_t) s_list.count, 4u);
   const compat_entry *entry = &s_list.entries[0];
   WII_CHECK_U32((uint32_t) entry->status, COMPAT_RUNS);
   WII_CHECK(strcmp(entry->name, "Bubble Harbor") == 0);
   WII_CHECK(strcmp(entry->slug, "bubbleharbor") == 0);
   WII_CHECK(strcmp(entry->speed, "96%") == 0);
   WII_CHECK(strcmp(entry->build, "0.4.0") == 0);
   WII_CHECK(strcmp(entry->notes, "Plays \"well\".") == 0);
   entry = &s_list.entries[1];
   WII_CHECK_U32((uint32_t) entry->status, COMPAT_BOOTS);
   WII_CHECK(strcmp(entry->speed, "2\xE2\x80\x93" "16%") == 0);
   WII_CHECK(strcmp(entry->notes, "One two \xF0\x9F\x98\x80") == 0);
   WII_CHECK(entry->slug[0] == '\0' && entry->build[0] == '\0');
   WII_CHECK_U32((uint32_t) s_list.entries[2].status, COMPAT_BROKEN);
   WII_CHECK_U32((uint32_t) s_list.entries[3].status, COMPAT_UNTESTED); /* not a known word */
}

WII_TEST(compat_refuses_other_formats)
{
   WII_CHECK(!parse("{\"schema\": 2, \"entries\": []}"));
   WII_CHECK(!parse("{\"schema\": 10, \"entries\": []}"));
   WII_CHECK(!parse("{\"schema\": \"1\", \"entries\": []}"));
   WII_CHECK(!parse("{\"entries\": []}"));
   WII_CHECK(!parse("{\"schema\": 1}"));
   WII_CHECK(!parse("{\"schema\": 1, \"entries\": {}}"));
   WII_CHECK(!parse("{\"schema\": 1, \"entries\": [1]}"));
   WII_CHECK(!parse("{\"schema\": 1, \"entries\": []} x"));
   WII_CHECK(!parse("{\"schema\": 1, \"entries\": [],}"));
   WII_CHECK(!parse("<!DOCTYPE html><html></html>"));
   WII_CHECK(!parse(""));
   WII_CHECK(!compat_parse(&s_list, NULL, 0));
   WII_CHECK(parse("{\"schema\": 1, \"entries\": []}"));
   WII_CHECK_U32((uint32_t) s_list.count, 0u);
   WII_CHECK(parse("{\"entries\": [{}], \"schema\": 1}"));
   WII_CHECK_U32((uint32_t) s_list.count, 1u);
}

WII_TEST(compat_refuses_bad_strings)
{
   static const char *const bad[] = {
      "\\ud83d", "\\udc00", "\\ud83d\\u0041", "\\u12g4", "\\x", "\n",
      "\x80", "\xC0\x80", "\xE2\x80", "\xED\xA0\x80", "\xF5\x80\x80\x80",
   };
   for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
      char text[128];
      snprintf(text, sizeof(text), "{\"schema\": 1, \"entries\": [{\"name\": \"%s\"}]}", bad[i]);
      WII_CHECK(!parse(text));
      WII_CHECK_U32((uint32_t) s_list.count, 0u);
   }
}

/* A list cut off anywhere is refused, and damage never reads past the end.
 * The copy is exactly as long as the text, for the sanitizers. */
WII_TEST(compat_survives_damage)
{
   const size_t size = strlen(s_sample) - 1u; /* without the last newline */
   for (size_t cut = 0; cut < size; cut++) {
      char *copy = malloc(cut + 1u);
      memcpy(copy + 1, s_sample, cut);
      WII_CHECK(!compat_parse(&s_list, copy + 1, cut));
      free(copy);
   }
   static const char marks[] = "\"\\{}[],:0u\x80\x01";
   char *copy = malloc(size);
   for (size_t at = 0; at < size; at++) {
      for (size_t i = 0; i < sizeof(marks); i++) {
         memcpy(copy, s_sample, size);
         copy[at] = marks[i];
         (void) compat_parse(&s_list, copy, size);
         WII_CHECK(s_list.count <= 5u);
      }
   }
   free(copy);
}

WII_TEST(compat_refuses_deep_nesting)
{
   static char text[4096];
   strcpy(text, "{\"schema\": 1, \"entries\": [], \"x\": ");
   const size_t start = strlen(text);
   memset(text + start, '[', 3000);
   text[start + 3000] = '\0';
   WII_CHECK(!parse(text));
}

WII_TEST(compat_cuts_long_text_between_characters)
{
   static char text[4096];
   strcpy(text, "{\"schema\": 1, \"entries\": [{\"speed\": \"");
   for (unsigned i = 0; i < 100u; i++) {
      strcat(text, "\xE2\x80\x93"); /* three bytes each */
   }
   strcat(text, "\"}]}");
   WII_CHECK(parse(text));
   WII_CHECK_U32((uint32_t) strlen(s_list.entries[0].speed), 21u); /* seven of them */
}

WII_TEST(compat_keeps_only_what_fits)
{
   static const char start[] = "{\"schema\": 1, \"entries\": [{}";
   static const char entry[] = ",{\"a\":[]}";
   enum { ENTRIES = COMPAT_MAX_ENTRIES + 5, ENTRY = sizeof(entry) - 1 };
   static char text[sizeof(start) + (size_t) ENTRIES * ENTRY + sizeof("]}")];
   strcpy(text, start);
   char *end = text + strlen(text);
   for (unsigned i = 0; i < ENTRIES; i++) {
      memcpy(end, entry, ENTRY);
      end += ENTRY;
   }
   strcpy(end, "]}");
   WII_CHECK(parse(text));
   WII_CHECK_U32((uint32_t) s_list.count, COMPAT_MAX_ENTRIES);
}

WII_TEST(compat_finds_apps_by_folder_then_name)
{
   WII_CHECK(parse(s_sample));
   WII_CHECK(compat_find(&s_list, "BubbleHarbor", "x") == &s_list.entries[0]);
   /* No slug: by name, spelled a little differently. */
   WII_CHECK(compat_find(&s_list, "chess", "river-chess") == &s_list.entries[1]);
   WII_CHECK(compat_find(&s_list, "chess", "River Chess GX") == &s_list.entries[1]);
   WII_CHECK(compat_find(&s_list, "chess", "River Chess 2") == NULL);
   /* With a slug the name does not count: another app may be called that. */
   WII_CHECK(compat_find(&s_list, "other", "Card Table") == NULL);
   WII_CHECK(compat_find(&s_list, "", "") == NULL);
   WII_CHECK(compat_find(&s_list, "bubble", "") == NULL);
}

WII_TEST(compat_names_its_ratings)
{
   WII_CHECK(strcmp(compat_status_name(COMPAT_RUNS), "Runs") == 0);
   WII_CHECK(strcmp(compat_status_name(COMPAT_UNTESTED), "Untested") == 0);
}
