/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "files.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define COPY_BLOCK 32768u

/* The error a failed call left, never 0. */
static int
last_error(void)
{
   return errno != 0 ? errno : EIO;
}

static int
compare_entries(const void *a, const void *b)
{
   const fm_entry *x = a;
   const fm_entry *y = b;

   if (x->folder != y->folder) {
      return x->folder ? -1 : 1;
   }
   const int order = strcasecmp(x->name, y->name);
   return order != 0 ? order : strcmp(x->name, y->name);
}

int
fm_join(char out[FM_PATH_MAX], const char *folder, const char *name)
{
   const size_t length = strlen(folder);
   const char *slash = length > 0 && folder[length - 1] == '/' ? "" : "/";
   const int written = snprintf(out, FM_PATH_MAX, "%s%s%s", folder, slash, name);

   return written < 0 || (size_t) written >= FM_PATH_MAX ? ENAMETOOLONG : 0;
}

void
fm_list_free(fm_list *list)
{
   for (size_t i = 0; i < list->count; i++) {
      free(list->entries[i].name);
   }
   free(list->entries);
   list->entries = NULL;
   list->count = 0;
}

int
fm_list_read(fm_list *list, const char *path)
{
   size_t capacity = 0;
   int error = 0;

   list->entries = NULL;
   list->count = 0;
   DIR *folder = opendir(path);
   if (!folder) {
      return last_error();
   }
   for (;;) {
      errno = 0;
      const struct dirent *found = readdir(folder);
      if (!found) {
         error = errno;
         break;
      }
      if (strcmp(found->d_name, ".") == 0 || strcmp(found->d_name, "..") == 0) {
         continue;
      }
      if (list->count == capacity) {
         capacity = capacity ? capacity * 2u : 32u;
         fm_entry *grown = realloc(list->entries, capacity * sizeof(*grown));
         if (!grown) {
            error = ENOMEM;
            break;
         }
         list->entries = grown;
      }
      const size_t size = strlen(found->d_name) + 1u;
      char *name = malloc(size);
      if (!name) {
         error = ENOMEM;
         break;
      }
      memcpy(name, found->d_name, size);
      list->entries[list->count].name = name;
      list->entries[list->count].folder = found->d_type == DT_DIR;
      list->count++;
   }
   closedir(folder);
   if (error != 0) {
      fm_list_free(list);
      return error;
   }
   if (list->count > 1) {
      qsort(list->entries, list->count, sizeof(*list->entries), compare_entries);
   }
   return 0;
}

bool
fm_path_within(const char *path, const char *folder)
{
   size_t length = strlen(folder);

   while (length > 0 && folder[length - 1] == '/') {
      length--;
   }
   return strncasecmp(path, folder, length) == 0 &&
          (path[length] == '\0' || path[length] == '/');
}

/* 0 if nothing is at @p path, EEXIST if something is. */
static int
check_free(const char *path)
{
   struct stat info;

   if (stat(path, &info) == 0) {
      return EEXIST;
   }
   return errno == ENOENT ? 0 : last_error();
}

static bool
step(fm_work *work, const char *path)
{
   return !work->step || work->step(work->ctx, work, path);
}

int
fm_measure(const char *path, fm_work *work)
{
   struct stat info;

   if (!step(work, path)) {
      return ECANCELED;
   }
   if (stat(path, &info) != 0) {
      return last_error();
   }
   if (!S_ISDIR(info.st_mode)) {
      work->files++;
      work->bytes += (uint64_t) info.st_size;
      return 0;
   }
   work->folders++;

   fm_list list;
   int error = fm_list_read(&list, path);
   char *inner = malloc(FM_PATH_MAX);
   if (error == 0 && !inner) {
      error = ENOMEM;
   }
   for (size_t i = 0; i < list.count && error == 0; i++) {
      error = fm_join(inner, path, list.entries[i].name);
      if (error == 0) {
         error = fm_measure(inner, work);
      }
   }
   free(inner);
   fm_list_free(&list);
   return error;
}

static int
copy_file(const char *from, const char *to, fm_work *work)
{
   int error = 0;
   char *block = malloc(COPY_BLOCK);
   if (!block) {
      return ENOMEM;
   }
   FILE *in = fopen(from, "rb");
   if (!in) {
      error = last_error();
      free(block);
      return error;
   }
   FILE *out = fopen(to, "wb");
   if (!out) {
      error = last_error();
   }
   while (error == 0) {
      errno = 0;
      const size_t got = fread(block, 1, COPY_BLOCK, in);
      if (got == 0) {
         error = ferror(in) ? last_error() : 0;
         break;
      }
      if (fwrite(block, 1, got, out) != got) {
         error = errno != 0 ? errno : ENOSPC;
         break;
      }
      work->bytes += got;
      if (!step(work, from)) {
         error = ECANCELED;
      }
   }
   errno = 0;
   if (out && fclose(out) != 0 && error == 0) {
      error = errno != 0 ? errno : ENOSPC; /* the last block did not fit */
   }
   fclose(in);
   free(block);
   if (error == 0) {
      work->files++;
   }
   return error;
}

/* Copy to a path that is free. */
static int
copy_tree(const char *from, const char *to, fm_work *work)
{
   struct stat info;

   if (!step(work, from)) {
      return ECANCELED;
   }
   if (stat(from, &info) != 0) {
      return last_error();
   }
   if (!S_ISDIR(info.st_mode)) {
      return copy_file(from, to, work);
   }
   if (mkdir(to, 0777) != 0) {
      return last_error();
   }
   work->folders++;

   fm_list list;
   int error = fm_list_read(&list, from);
   char *paths = malloc(2u * FM_PATH_MAX);
   if (error == 0 && !paths) {
      error = ENOMEM;
   }
   for (size_t i = 0; i < list.count && error == 0; i++) {
      error = fm_join(paths, from, list.entries[i].name);
      if (error == 0) {
         error = fm_join(paths + FM_PATH_MAX, to, list.entries[i].name);
      }
      if (error == 0) {
         error = copy_tree(paths, paths + FM_PATH_MAX, work);
      }
   }
   free(paths);
   fm_list_free(&list);
   return error;
}

int
fm_copy(const char *from, const char *to, fm_work *work)
{
   if (fm_path_within(to, from)) {
      return strcasecmp(from, to) == 0 ? EEXIST : EINVAL;
   }
   int error = check_free(to);
   if (error != 0) {
      return error;
   }
   error = copy_tree(from, to, work);
   if (error != 0) {
      /* The target was free, so all of it is ours. */
      fm_work undo = { 0 };
      struct stat made;
      const bool folder = stat(to, &made) == 0 && S_ISDIR(made.st_mode);
      (void) fm_delete(to, folder, &undo);
   }
   return error;
}

int
fm_move(const char *from, const char *to)
{
   if (fm_path_within(to, from)) {
      return strcasecmp(from, to) == 0 ? EEXIST : EINVAL;
   }
   const int error = check_free(to);
   if (error != 0) {
      return error;
   }
   return rename(from, to) == 0 ? 0 : last_error();
}

int
fm_delete(const char *path, bool folder, fm_work *work)
{
   if (!step(work, path)) {
      return ECANCELED;
   }
   if (!folder) {
      if (unlink(path) != 0) {
         return last_error();
      }
      work->files++;
      return 0;
   }

   /* The names are read before anything is deleted. */
   fm_list list;
   int error = fm_list_read(&list, path);
   char *inner = malloc(FM_PATH_MAX);
   if (error == 0 && !inner) {
      error = ENOMEM;
   }
   for (size_t i = 0; i < list.count && error == 0; i++) {
      error = fm_join(inner, path, list.entries[i].name);
      if (error == 0) {
         error = fm_delete(inner, list.entries[i].folder, work);
      }
   }
   free(inner);
   fm_list_free(&list);
   if (error == 0) {
      if (rmdir(path) != 0) {
         return last_error();
      }
      work->folders++;
   }
   return error;
}

int
fm_make_folder(const char *path)
{
   const int error = check_free(path);

   if (error != 0) {
      return error;
   }
   return mkdir(path, 0777) == 0 ? 0 : last_error();
}
