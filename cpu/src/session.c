/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/session.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "wii/title.h"

/* Letters of the program's name in an ID. */
#define ID_NAME 24u

uint32_t
wii_session_crc32(const uint8_t *bytes, size_t size)
{
   uint32_t table[256];
   for (uint32_t i = 0; i < 256u; i++) {
      uint32_t c = i;
      for (unsigned bit = 0; bit < 8u; bit++) {
         c = (c >> 1) ^ ((c & 1u) ? 0xEDB88320u : 0u);
      }
      table[i] = c;
   }
   uint32_t crc = 0xFFFFFFFFu;
   for (size_t i = 0; i < size; i++) {
      crc = (crc >> 8) ^ table[(crc ^ bytes[i]) & 0xFFu];
   }
   return ~crc;
}

void
wii_session_program_name(const char *path, char name[WII_SESSION_NAME])
{
   uint64_t title;
   if (wii_title_from_path(path, &title)) {
      wii_title_code(title, name);
      return;
   }
   const char *start = path;
   const char *folder = NULL;
   size_t folder_length = 0;
   for (const char *p = path; *p; p++) {
      if (*p == '/') {
         folder = start;
         folder_length = (size_t) (p - start);
         start = p + 1;
      }
   }
   size_t length = strlen(start);
   if (folder_length != 0 &&
       (strcmp(start, "boot.dol") == 0 || strcmp(start, "boot.elf") == 0)) {
      start = folder;
      length = folder_length;
   } else {
      const char *dot = strrchr(start, '.');
      if (dot && dot != start) {
         length = (size_t) (dot - start);
      }
      /* "Name [ABCD01]" / "ABCD01" */
      const char *end = folder + folder_length;
      if (length == 6u && folder_length > 9u && end[-1] == ']' && end[-8] == '[' &&
          end[-9] == ' ' && memcmp(end - 7, start, 6) == 0) {
         start = folder;
         length = folder_length - 9u;
      }
   }
   if (length == 0) {
      start = "none";
      length = 4;
   }
   if (length >= WII_SESSION_NAME) {
      length = WII_SESSION_NAME - 1u;
   }
   for (size_t i = 0; i < length; i++) {
      name[i] = (unsigned char) start[i] < 0x20u ? '_' : start[i];
   }
   name[length] = '\0';
}

void
wii_session_make_id(wii_session *session, uint32_t unique)
{
   char slug[ID_NAME + 1u];
   size_t n = 0;
   for (const char *p = session->name; *p && n < ID_NAME; p++) {
      const char c = *p >= 'A' && *p <= 'Z' ? (char) (*p - 'A' + 'a') : *p;
      if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
         slug[n++] = c;
      } else if (n != 0 && slug[n - 1u] != '-') {
         slug[n++] = '-';
      }
   }
   while (n != 0 && slug[n - 1u] == '-') {
      n--;
   }
   slug[n] = '\0';
   const wii_session_time *t = &session->started;
   snprintf(session->id, sizeof(session->id), "%04u%02u%02u-%02u%02u%02u-%s-%04x",
            t->year % 10000u, t->month % 100u, t->day % 100u, t->hour % 100u, t->minute % 100u,
            t->second % 100u, n ? slug : "program", (unsigned) ((unique ^ (unique >> 16)) & 0xFFFFu));
}

size_t
wii_session_format(const wii_session *session, char *text, size_t size)
{
   const wii_session_time *t = &session->started;
   int used = snprintf(text, size,
                       "format=1\nid=%s\nname=%s\nbuild=%s\ncommit=%s\nprogram=%s\n"
                       "size=%u\ncrc32=%08X\nstarted=%04u-%02u-%02u %02u:%02u:%02u\nstate=%s\n",
                       session->id, session->name, session->build, session->commit,
                       session->program, (unsigned) session->size, (unsigned) session->crc32,
                       t->year, t->month, t->day, t->hour, t->minute, t->second,
                       session->halt ? "ended" : "running");
   if (used < 0 || (size_t) used >= size) {
      return 0;
   }
   if (session->halt) {
      const int more = snprintf(text + used, size - (size_t) used,
                                "halt=%s\nseconds=%u\nsd_written=%u\nsd_removed=%u\n"
                                "sd_failures=%u\n",
                                session->halt, (unsigned) session->seconds,
                                (unsigned) session->sd_written, (unsigned) session->sd_removed,
                                (unsigned) session->sd_failures);
      if (more < 0 || (size_t) more >= size - (size_t) used) {
         return 0;
      }
      used += more;
   }
   return (size_t) used;
}
