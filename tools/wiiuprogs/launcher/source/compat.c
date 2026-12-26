/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "compat.h"

#include <string.h>

/** Deepest nesting read; the list needs three. */
#define MAX_DEPTH 16u

/** The text still to read. After a mistake `ok` is false for good. */
typedef struct reader
{
   const char *at;
   const char *end;
   bool ok;
} reader;

static char
lower(char c)
{
   return c >= 'A' && c <= 'Z' ? (char) (c - 'A' + 'a') : c;
}

static bool
is_digit(char c)
{
   return c >= '0' && c <= '9';
}

/* The next character that is not white space, or NUL at the end. */
static char
peek(reader *in)
{
   while (in->at < in->end &&
          (*in->at == ' ' || *in->at == '\t' || *in->at == '\r' || *in->at == '\n')) {
      in->at++;
   }
   return in->ok && in->at < in->end ? *in->at : '\0';
}

static bool
take(reader *in, char expected)
{
   if (peek(in) == expected && expected != '\0') {
      in->at++;
      return true;
   }
   return false;
}

static void
need(reader *in, char expected)
{
   if (!take(in, expected)) {
      in->ok = false;
   }
}

/* Add one character as UTF-8, whole or not at all. Once one does not fit,
 * nothing more is added. */
static void
put_character(char *out, size_t size, size_t *used, bool *full, uint32_t code)
{
   char bytes[4];
   size_t count;
   if (code < 0x20u || code == 0x7Fu) {
      code = ' ';
   }
   if (code < 0x80u) {
      bytes[0] = (char) code;
      count = 1;
   } else if (code < 0x800u) {
      bytes[0] = (char) (0xC0u | code >> 6);
      bytes[1] = (char) (0x80u | (code & 0x3Fu));
      count = 2;
   } else if (code < 0x10000u) {
      bytes[0] = (char) (0xE0u | code >> 12);
      bytes[1] = (char) (0x80u | (code >> 6 & 0x3Fu));
      bytes[2] = (char) (0x80u | (code & 0x3Fu));
      count = 3;
   } else {
      bytes[0] = (char) (0xF0u | code >> 18);
      bytes[1] = (char) (0x80u | (code >> 12 & 0x3Fu));
      bytes[2] = (char) (0x80u | (code >> 6 & 0x3Fu));
      bytes[3] = (char) (0x80u | (code & 0x3Fu));
      count = 4;
   }
   if (*full || *used + count >= size) {
      *full = true;
      return;
   }
   memcpy(out + *used, bytes, count);
   *used += count;
}

/* The four digits after \u. */
static uint32_t
read_hex(reader *in)
{
   uint32_t value = 0;
   for (unsigned i = 0; i < 4u; i++) {
      const char c = in->at < in->end ? lower(*in->at++) : '\0';
      if (is_digit(c)) {
         value = value << 4 | (uint32_t) (c - '0');
      } else if (c >= 'a' && c <= 'f') {
         value = value << 4 | (uint32_t) (c - 'a' + 10);
      } else {
         in->ok = false;
         return 0;
      }
   }
   return value;
}

/* What follows a backslash. */
static uint32_t
read_escape(reader *in)
{
   const char c = in->at < in->end ? *in->at++ : '\0';
   switch (c) {
   case '"':
   case '\\':
   case '/':
      return (uint32_t) c;
   case 'b':
   case 'f':
   case 'n':
   case 'r':
   case 't':
      return ' ';
   case 'u':
      break;
   default:
      in->ok = false;
      return 0;
   }
   const uint32_t first = read_hex(in);
   if (first < 0xD800u || first > 0xDFFFu) {
      return first;
   }
   /* Above 0xFFFF: two in a row. */
   if (first <= 0xDBFFu && in->end - in->at >= 6 && in->at[0] == '\\' && in->at[1] == 'u') {
      in->at += 2;
      const uint32_t second = read_hex(in);
      if (second >= 0xDC00u && second <= 0xDFFFu) {
         return 0x10000u + ((first - 0xD800u) << 10) + (second - 0xDC00u);
      }
   }
   in->ok = false;
   return 0;
}

/* A character that is not ASCII, `first` being its first byte. */
static uint32_t
read_utf8(reader *in, uint8_t first)
{
   static const uint32_t least[4] = { 0, 0x80u, 0x800u, 0x10000u };
   const unsigned more = first >= 0xF0u ? 3u : first >= 0xE0u ? 2u : 1u;
   uint32_t code = first & (0x3Fu >> more);
   if (first < 0xC2u || first > 0xF4u || (size_t) (in->end - in->at) < more) {
      in->ok = false;
      return 0;
   }
   for (unsigned i = 0; i < more; i++) {
      const uint8_t next = (uint8_t) *in->at++;
      if ((next & 0xC0u) != 0x80u) {
         in->ok = false;
         return 0;
      }
      code = code << 6 | (next & 0x3Fu);
   }
   if (code < least[more] || code > 0x10FFFFu || (code >= 0xD800u && code <= 0xDFFFu)) {
      in->ok = false;
   }
   return code;
}

/* A string, cut to fit `out`; `size` 0 skips it. */
static void
read_string(reader *in, char *out, size_t size)
{
   size_t used = 0;
   bool full = size == 0;
   need(in, '"');
   while (in->ok) {
      if (in->at == in->end) {
         in->ok = false;
         break;
      }
      const uint8_t c = (uint8_t) *in->at++;
      if (c == '"') {
         break;
      }
      uint32_t code = c;
      if (c == '\\') {
         code = read_escape(in);
      } else if (c < 0x20u) {
         in->ok = false;
      } else if (c >= 0x80u) {
         code = read_utf8(in, c);
      }
      if (in->ok) {
         put_character(out, size, &used, &full, code);
      }
   }
   if (size > 0) {
      out[used] = '\0';
   }
}

static void
skip_digits(reader *in)
{
   const char *start = in->at;
   while (in->at < in->end && is_digit(*in->at)) {
      in->at++;
   }
   if (in->at == start) {
      in->ok = false;
   }
}

static void
skip_number(reader *in)
{
   if (in->at < in->end && *in->at == '-') {
      in->at++;
   }
   skip_digits(in);
   if (in->at < in->end && *in->at == '.') {
      in->at++;
      skip_digits(in);
   }
   if (in->at < in->end && lower(*in->at) == 'e') {
      in->at++;
      if (in->at < in->end && (*in->at == '+' || *in->at == '-')) {
         in->at++;
      }
      skip_digits(in);
   }
}

static void
skip_word(reader *in, const char *word)
{
   const size_t length = strlen(word);
   if ((size_t) (in->end - in->at) < length || memcmp(in->at, word, length) != 0) {
      in->ok = false;
      return;
   }
   in->at += length;
}

/* The next key of an object, or false at its end. `first` starts true. */
static bool
next_key(reader *in, bool *first, char *key, size_t size)
{
   if (take(in, '}')) {
      return false;
   }
   if (!*first) {
      need(in, ',');
   }
   *first = false;
   read_string(in, key, size);
   need(in, ':');
   return in->ok;
}

/* Whether an array has another value. */
static bool
next_value(reader *in, bool *first)
{
   if (take(in, ']')) {
      return false;
   }
   if (!*first) {
      need(in, ',');
   }
   *first = false;
   return in->ok;
}

static void
skip_value(reader *in, unsigned depth)
{
   if (depth > MAX_DEPTH) {
      in->ok = false;
      return;
   }
   bool first = true;
   char key[1];
   switch (peek(in)) {
   case '{':
      in->at++;
      while (next_key(in, &first, key, 0)) {
         skip_value(in, depth + 1u);
      }
      break;
   case '[':
      in->at++;
      while (next_value(in, &first)) {
         skip_value(in, depth + 1u);
      }
      break;
   case '"':
      read_string(in, NULL, 0);
      break;
   case 't':
      skip_word(in, "true");
      break;
   case 'f':
      skip_word(in, "false");
      break;
   case 'n':
      skip_word(in, "null");
      break;
   default:
      skip_number(in);
      break;
   }
}

static compat_status
status_from(const char *word)
{
   for (compat_status status = COMPAT_BROKEN; status <= COMPAT_RUNS; status++) {
      if (strcmp(word, compat_status_name(status)) == 0) {
         return status;
      }
   }
   return COMPAT_UNTESTED; /* also what a later site may add */
}

static void
read_entry(reader *in, compat_entry *entry)
{
   memset(entry, 0, sizeof(*entry));
   const struct
   {
      const char *key;
      char *text;
      size_t size;
   } fields[] = {
      { "name", entry->name, sizeof(entry->name) },
      { "slug", entry->slug, sizeof(entry->slug) },
      { "speed", entry->speed, sizeof(entry->speed) },
      { "build", entry->build, sizeof(entry->build) },
      { "notes", entry->notes, sizeof(entry->notes) },
   };
   bool first = true;
   char key[16];
   need(in, '{');
   while (in->ok && next_key(in, &first, key, sizeof(key))) {
      if (peek(in) != '"') { /* null: not known */
         skip_value(in, 3);
         continue;
      }
      if (strcmp(key, "status") == 0) {
         char word[16];
         read_string(in, word, sizeof(word));
         entry->status = status_from(word);
         continue;
      }
      bool known = false;
      for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]) && !known; i++) {
         if (strcmp(key, fields[i].key) == 0) {
            read_string(in, fields[i].text, fields[i].size);
            known = true;
         }
      }
      if (!known) {
         skip_value(in, 3);
      }
   }
}

bool
compat_parse(compat_list *list, const char *text, size_t size)
{
   reader in = { text, text + size, text != NULL && size <= COMPAT_MAX_FILE };
   bool schema = false;
   bool entries = false;
   bool first = true;
   char key[16];
   list->count = 0;
   need(&in, '{');
   while (in.ok && next_key(&in, &first, key, sizeof(key))) {
      if (strcmp(key, "schema") == 0) {
         const char *start = (peek(&in), in.at);
         skip_value(&in, 1);
         schema = in.ok && in.at - start == 1 && *start == '0' + COMPAT_SCHEMA;
      } else if (strcmp(key, "entries") == 0 && peek(&in) == '[') {
         in.at++;
         entries = true;
         list->count = 0;
         bool first_entry = true;
         while (next_value(&in, &first_entry)) {
            if (list->count < COMPAT_MAX_ENTRIES) {
               read_entry(&in, &list->entries[list->count]);
               list->count++;
            } else {
               skip_value(&in, 2);
            }
         }
      } else {
         skip_value(&in, 1);
      }
   }
   (void) peek(&in);
   if (!in.ok || in.at != in.end || !schema || !entries) {
      list->count = 0;
      return false;
   }
   return true;
}

static bool
same_text(const char *a, const char *b)
{
   while (*a != '\0' && lower(*a) == lower(*b)) {
      a++;
      b++;
   }
   return *a == *b;
}

/* What two spellings of a name have in common: letters and digits, small,
 * without what is in brackets and without a "GX" at the end. */
static void
plain_name(const char *name, char *out, size_t size)
{
   size_t used = 0;
   unsigned brackets = 0;
   for (; *name != '\0'; name++) {
      const char c = lower(*name);
      if (c == '(') {
         brackets++;
      } else if (c == ')') {
         brackets -= brackets > 0 ? 1u : 0u;
      } else if (brackets == 0 && used + 1u < size &&
                 (is_digit(c) || (c >= 'a' && c <= 'z') || (uint8_t) c >= 0x80u)) {
         out[used++] = c;
      }
   }
   if (used > 2u && out[used - 2u] == 'g' && out[used - 1u] == 'x') {
      used -= 2u;
   }
   out[used] = '\0';
}

const compat_entry *
compat_find(const compat_list *list, const char *folder, const char *name)
{
   for (uint32_t i = 0; i < list->count; i++) {
      const compat_entry *entry = &list->entries[i];
      if (entry->slug[0] != '\0' && same_text(entry->slug, folder)) {
         return entry;
      }
   }
   char wanted[128];
   plain_name(name, wanted, sizeof(wanted));
   for (uint32_t i = 0; i < list->count && wanted[0] != '\0'; i++) {
      const compat_entry *entry = &list->entries[i];
      char plain[128];
      plain_name(entry->name, plain, sizeof(plain));
      if (entry->slug[0] == '\0' && strcmp(plain, wanted) == 0) {
         return entry;
      }
   }
   return NULL;
}

const char *
compat_status_name(compat_status status)
{
   static const char *const names[] = { "Untested", "Broken", "Boots", "Runs" };
   return (unsigned) status <= COMPAT_RUNS ? names[status] : names[0];
}
