/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "app.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define LIST_ROW 3
#define LIST_ROWS 16
#define BOX_ROW 6
#define BOX_LEFT 4
#define BOX_WIDTH (FM_COLUMNS - 2 * BOX_LEFT)

#define KEY_ROWS 5u
#define KEY_COLUMNS 13u

/* Every character here is allowed in a FAT long name. */
static const char *const k_keys[2][KEY_ROWS - 1u] = {
   { "abcdefghijklm", "nopqrstuvwxyz", "0123456789-_.", "()[]!&'+,;=@#" },
   { "ABCDEFGHIJKLM", "NOPQRSTUVWXYZ", "0123456789-_.", "()[]!&'+,;=@#" }
};
/* The last row. */
enum
{
   KEY_SPACE,
   KEY_SHIFT,
   KEY_ERASE,
   KEY_DONE,
   KEY_CANCEL,
   KEY_WORDS
};
static const char *const k_words[KEY_WORDS] = { "Space", "Shift", "Erase",
                                                "Done", "Cancel" };

static const char *const k_actions[FM_ACTION_COUNT] = {
   "Copy", "Move", "Paste here", "Rename", "Delete", "New folder"
};

/* --- Drawing --- */

static void
put(fm_app *app, int row, int column, int colour, int background,
    const char *text)
{
   for (; *text != '\0' && column < FM_COLUMNS; text++) {
      const unsigned char c = (unsigned char) *text;
      if ((c & 0xC0u) == 0x80u) {
         continue; /* the rest of a UTF-8 character */
      }
      fm_cell *cell = &app->cells[row][column++];
      cell->character = c < 0x20u || c >= 0x7Fu ? '?' : (char) c;
      cell->colour = (uint8_t) colour;
      cell->background = (uint8_t) background;
   }
}

static void
fill(fm_app *app, int row, int column, int width, char character, int colour,
     int background)
{
   for (int i = 0; i < width; i++) {
      const fm_cell cell = { character, (uint8_t) colour, (uint8_t) background };
      app->cells[row][column + i] = cell;
   }
}

/* Characters, not bytes. */
static size_t
width_of(const char *text)
{
   size_t width = 0;

   for (; *text != '\0'; text++) {
      width += ((unsigned char) *text & 0xC0u) != 0x80u;
   }
   return width;
}

/* Shorten @p text to @p width characters: the end for names, the start for
 * paths, whose last part matters. */
static void
shorten(char *out, size_t size, const char *text, size_t width, bool keep_end)
{
   const size_t length = width_of(text);

   if (length <= width) {
      snprintf(out, size, "%s", text);
      return;
   }
   if (keep_end) {
      for (size_t skip = length - (width - 3u); skip > 0; skip--) {
         do {
            text++;
         } while (((unsigned char) *text & 0xC0u) == 0x80u);
      }
      snprintf(out, size, "...%s", text);
      return;
   }
   const char *end = text;
   for (size_t keep = width - 3u; keep > 0; keep--) {
      do {
         end++;
      } while (((unsigned char) *end & 0xC0u) == 0x80u);
   }
   snprintf(out, size, "%.*s...", (int) (end - text), text);
}

static void
size_text(char *out, size_t size, uint64_t bytes)
{
   static const char *const units[] = { "KB", "MB", "GB" };
   uint64_t tenths = bytes * 10u / 1024u;
   unsigned unit = 0;

   if (bytes < 1024u) {
      snprintf(out, size, "%u bytes", (unsigned) bytes);
      return;
   }
   while (tenths >= 10240u && unit < 2u) {
      tenths /= 1024u;
      unit++;
   }
   snprintf(out, size, "%u.%u %s", (unsigned) (tenths / 10u),
            (unsigned) (tenths % 10u), units[unit]);
}

static const char *
last_part(const char *path)
{
   const char *slash = strrchr(path, '/');
   return slash ? slash + 1 : path;
}

static const fm_entry *
current(const fm_app *app)
{
   return app->selected < app->list.count ? &app->list.entries[app->selected]
                                          : NULL;
}

static void
draw_list(fm_app *app)
{
   char text[FM_PATH_MAX];
   char line[2u * FM_COLUMNS * 4u];

   put(app, 0, 0, FM_CYAN, FM_BLACK, "Tucuxi file manager");
   shorten(text, sizeof(text), app->path, FM_COLUMNS, true);
   put(app, 1, 0, FM_WHITE, FM_BLACK, text);
   fill(app, 2, 0, FM_COLUMNS, '-', FM_BLUE, FM_BLACK);
   fill(app, LIST_ROW + LIST_ROWS, 0, FM_COLUMNS, '-', FM_BLUE, FM_BLACK);

   if (app->list.count == 0) {
      put(app, LIST_ROW, 2, FM_WHITE, FM_BLACK, "(this folder is empty)");
   }
   for (int i = 0; i < LIST_ROWS && app->top + (size_t) i < app->list.count; i++) {
      const size_t index = app->top + (size_t) i;
      const fm_entry *entry = &app->list.entries[index];
      const bool on = index == app->selected;
      const int background = on ? FM_BLUE : FM_BLACK;

      shorten(text, sizeof(text), entry->name, FM_COLUMNS - 3u, false);
      fill(app, LIST_ROW + i, 0, FM_COLUMNS, ' ', FM_WHITE, background);
      put(app, LIST_ROW + i, 0, FM_YELLOW, background, on ? ">" : " ");
      put(app, LIST_ROW + i, 2, entry->folder ? FM_YELLOW : FM_WHITE, background, text);
      if (entry->folder) {
         put(app, LIST_ROW + i, 2 + (int) width_of(text), FM_YELLOW, background, "/");
      }
   }

   const int below = LIST_ROW + LIST_ROWS + 1;
   const fm_entry *entry = current(app);
   if (entry) {
      struct stat info;
      snprintf(line, sizeof(line), "%u of %u", (unsigned) app->selected + 1u,
               (unsigned) app->list.count);
      put(app, below, 0, FM_WHITE, FM_BLACK, line);
      if (entry->folder) {
         put(app, below, 16, FM_WHITE, FM_BLACK, "Folder");
      } else if (fm_join(text, app->path, entry->name) == 0 && stat(text, &info) == 0) {
         size_text(line, sizeof(line), (uint64_t) info.st_size);
         put(app, below, 16, FM_WHITE, FM_BLACK, line);
      }
   }
   if (app->clip[0] != '\0') {
      shorten(text, sizeof(text), last_part(app->clip), 24, false);
      snprintf(line, sizeof(line), "%s \"%.120s\": open a folder, then + and Paste",
               app->clip_move ? "Move" : "Copy", text);
      put(app, below + 1, 0, FM_GREEN, FM_BLACK, line);
   }
   put(app, FM_ROWS - 2, 0, FM_CYAN, FM_BLACK,
       "Up/Down: choose   Left/Right: page   A: open   B: back");
   put(app, FM_ROWS - 1, 0, FM_CYAN, FM_BLACK,
       "+: copy, move, rename, delete, new folder   HOME: leave");
}

/* An empty box over the list. */
static void
draw_box(fm_app *app, int rows, const char *title)
{
   for (int row = 0; row < rows + 2; row++) {
      const bool edge = row == 0 || row == rows + 1;
      fill(app, BOX_ROW + row, BOX_LEFT, BOX_WIDTH, edge ? '-' : ' ', FM_CYAN, FM_BLACK);
      app->cells[BOX_ROW + row][BOX_LEFT].character = edge ? '+' : '|';
      app->cells[BOX_ROW + row][BOX_LEFT + BOX_WIDTH - 1].character = edge ? '+' : '|';
   }
   if (title) {
      put(app, BOX_ROW, BOX_LEFT + 2, FM_CYAN, FM_BLACK, title);
   }
}

static void
draw_choice(fm_app *app, int row, int column, const char *text, bool on)
{
   put(app, row, column, on ? FM_YELLOW : FM_WHITE, on ? FM_BLUE : FM_BLACK, " ");
   put(app, row, column + 1, on ? FM_YELLOW : FM_WHITE, on ? FM_BLUE : FM_BLACK, text);
   put(app, row, column + 1 + (int) strlen(text), FM_WHITE,
       on ? FM_BLUE : FM_BLACK, " ");
}

static void
draw_text(fm_app *app)
{
   for (int i = 0; i < 3; i++) {
      put(app, BOX_ROW + 1 + i, BOX_LEFT + 3, FM_WHITE, FM_BLACK, app->text[i]);
   }
}

static void
draw_keyboard(fm_app *app)
{
   char text[FM_NAME_MAX];

   draw_box(app, 11, app->naming_folder ? " Name of the new folder " : " New name ");
   shorten(text, sizeof(text), app->name, BOX_WIDTH - 8, true);
   put(app, BOX_ROW + 2, BOX_LEFT + 3, FM_WHITE, FM_BLACK, text);
   put(app, BOX_ROW + 2, BOX_LEFT + 3 + (int) width_of(text), FM_GREEN, FM_BLACK, "_");
   for (unsigned row = 0; row < KEY_ROWS - 1u; row++) {
      for (unsigned column = 0; column < KEY_COLUMNS; column++) {
         const char key[2] = { k_keys[app->shift][row][column], '\0' };
         draw_choice(app, BOX_ROW + 4 + (int) row, BOX_LEFT + 3 + (int) column * 4, key,
                     row == app->key_row && column == app->key_column);
      }
   }
   for (unsigned word = 0; word < KEY_WORDS; word++) {
      draw_choice(app, BOX_ROW + 9, BOX_LEFT + 3 + (int) word * 10, k_words[word],
                  app->key_row == KEY_ROWS - 1u && app->key_column == word);
   }
   put(app, BOX_ROW + 11, BOX_LEFT + 3, FM_CYAN, FM_BLACK,
       "A: type   B: erase   +: done");
}

void
fm_app_draw(fm_app *app)
{
   for (int row = 0; row < FM_ROWS; row++) {
      fill(app, row, 0, FM_COLUMNS, ' ', FM_WHITE, FM_BLACK);
   }
   draw_list(app);
   switch (app->screen) {
   case FM_SCREEN_LIST:
      break;
   case FM_SCREEN_MENU:
      draw_box(app, (int) app->menu_count + 2, " What to do ");
      for (unsigned i = 0; i < app->menu_count; i++) {
         draw_choice(app, BOX_ROW + 2 + (int) i, BOX_LEFT + 3, k_actions[app->menu[i]],
                     i == app->menu_selected);
      }
      break;
   case FM_SCREEN_CONFIRM:
      draw_box(app, 6, " Delete ");
      draw_text(app);
      draw_choice(app, BOX_ROW + 5, BOX_LEFT + 3, "No", !app->confirm_yes);
      draw_choice(app, BOX_ROW + 5, BOX_LEFT + 12, "Yes, delete", app->confirm_yes);
      break;
   case FM_SCREEN_KEYBOARD:
      draw_keyboard(app);
      break;
   case FM_SCREEN_MESSAGE:
      draw_box(app, 5, NULL);
      draw_text(app);
      put(app, BOX_ROW + 5, BOX_LEFT + 3, FM_CYAN, FM_BLACK, "A: go on");
      break;
   case FM_SCREEN_WORKING:
      draw_box(app, 5, NULL);
      draw_text(app);
      put(app, BOX_ROW + 5, BOX_LEFT + 3, FM_CYAN, FM_BLACK, "Hold B: stop");
      break;
   }
}

/* --- Text of the boxes --- */

static void
set_text(fm_app *app, int line, const char *format, ...)
{
   char whole[FM_PATH_MAX];
   va_list args;

   va_start(args, format);
   vsnprintf(whole, sizeof(whole), format, args);
   va_end(args);
   /* Text that is too long is cut at the edge of the box, by bytes. */
   whole[BOX_WIDTH - 6] = '\0';
   memcpy(app->text[line], whole, strlen(whole) + 1u);
}

static void
clear_text(fm_app *app)
{
   memset(app->text, 0, sizeof(app->text));
}

/* A name for a sentence: short, in quotes. */
static const char *
quoted(char out[64], const char *name)
{
   char text[64];

   shorten(text, sizeof(text) - 2u, name, 30, false);
   snprintf(out, 64, "\"%.61s\"", text);
   return out;
}

static const char *
reason(int error)
{
   switch (error) {
   case EEXIST:
      return "There is already something with that name here.";
   case EINVAL:
      return "A folder cannot go into itself.";
   case ENOSPC:
      return "The card is full.";
   case ENAMETOOLONG:
      return "The name is too long.";
   case ENOENT:
      return "It is no longer there.";
   case EACCES:
   case EPERM:
   case EROFS:
      return "It is write-protected.";
   case ENOMEM:
      return "There is not enough memory.";
   case ECANCELED:
      return "Stopped.";
   default:
      return "The card could not be read or written.";
   }
}

static void
show_error(fm_app *app, const char *what, int error)
{
   clear_text(app);
   set_text(app, 0, "%s", what);
   set_text(app, 1, "%s", reason(error));
   if (error != ECANCELED) {
      set_text(app, 2, "(error %d)", error);
   }
   app->screen = FM_SCREEN_MESSAGE;
}

/* --- Actions --- */

static void
keep_visible(fm_app *app)
{
   if (app->selected >= app->list.count) {
      app->selected = app->list.count ? app->list.count - 1u : 0;
   }
   if (app->selected < app->top) {
      app->top = app->selected;
   }
   if (app->selected >= app->top + LIST_ROWS) {
      app->top = app->selected - LIST_ROWS + 1u;
   }
}

/* Read the folder again and choose @p name if it is there. */
static int
reload(fm_app *app, const char *name)
{
   fm_list list;
   const int error = fm_list_read(&list, app->path);

   if (error != 0) {
      return error;
   }
   fm_list_free(&app->list);
   app->list = list;
   for (size_t i = 0; name && i < list.count; i++) {
      if (strcmp(list.entries[i].name, name) == 0) {
         app->selected = i;
      }
   }
   keep_visible(app);
   return 0;
}

static bool
at_root(const fm_app *app)
{
   return strcmp(app->path, app->root) == 0;
}

static void
go_up(fm_app *app)
{
   char name[FM_PATH_MAX];
   char old[FM_PATH_MAX];

   if (at_root(app)) {
      return;
   }
   strcpy(old, app->path);
   char *slash = strrchr(app->path, '/');
   strcpy(name, slash + 1);
   if ((size_t) (slash - app->path) < strlen(app->root)) {
      strcpy(app->path, app->root);
   } else {
      *slash = '\0';
   }
   const int error = reload(app, name);
   if (error != 0) {
      strcpy(app->path, old);
      show_error(app, "The folder could not be opened.", error);
   }
}

static void
open_menu(fm_app *app)
{
   app->menu_count = 0;
   app->menu_selected = 0;
   if (app->clip[0] != '\0') {
      app->menu[app->menu_count++] = FM_ACTION_PASTE;
   }
   if (current(app)) {
      app->menu[app->menu_count++] = FM_ACTION_COPY;
      app->menu[app->menu_count++] = FM_ACTION_MOVE;
      app->menu[app->menu_count++] = FM_ACTION_RENAME;
      app->menu[app->menu_count++] = FM_ACTION_DELETE;
   }
   app->menu[app->menu_count++] = FM_ACTION_NEW_FOLDER;
   app->screen = FM_SCREEN_MENU;
}

static void
open_selected(fm_app *app)
{
   char old[FM_PATH_MAX];
   char next[FM_PATH_MAX];
   const fm_entry *entry = current(app);

   if (!entry) {
      return;
   }
   if (!entry->folder) {
      open_menu(app);
      return;
   }
   int error = fm_join(next, app->path, entry->name);
   strcpy(old, app->path);
   if (error == 0) {
      strcpy(app->path, next);
      error = reload(app, NULL);
   }
   if (error != 0) {
      strcpy(app->path, old);
      show_error(app, "The folder could not be opened.", error);
      return;
   }
   app->selected = 0;
   app->top = 0;
}

static bool
work_step(void *ctx, const fm_work *work, const char *path)
{
   fm_app *app = ctx;
   char size[24];
   char name[64];

   size_text(size, sizeof(size), work->bytes);
   set_text(app, 1, "%s", quoted(name, last_part(path)));
   set_text(app, 2, "%u files, %u folders, %s", work->files, work->folders, size);
   return !app->working || app->working(app->ctx, app);
}

static fm_work
start_work(fm_app *app, const char *what)
{
   const fm_work work = { 0, 0, 0, work_step, app };

   clear_text(app);
   set_text(app, 0, "%s", what);
   app->screen = FM_SCREEN_WORKING;
   return work;
}

static void
ask_delete(fm_app *app)
{
   char path[FM_PATH_MAX];
   char name[64];
   const fm_entry *entry = current(app);
   int error = fm_join(path, app->path, entry->name);
   fm_work work = start_work(app, "Counting");

   if (error == 0) {
      error = fm_measure(path, &work);
   }
   if (error != 0) {
      show_error(app, "It could not be read, so it was not deleted.", error);
      return;
   }
   clear_text(app);
   set_text(app, 0, "Delete %s?", quoted(name, entry->name));
   if (entry->folder) {
      set_text(app, 1, "It holds %u files and %u folders.", work.files,
               work.folders - 1u);
   }
   set_text(app, 2, "This cannot be undone.");
   app->confirm_yes = false;
   app->screen = FM_SCREEN_CONFIRM;
}

/* What Paste would take is gone, or has another name now. */
static void
forget_clip(fm_app *app, const char *path)
{
   if (app->clip[0] != '\0' && fm_path_within(app->clip, path)) {
      app->clip[0] = '\0';
   }
}

static void
finish(fm_app *app, const char *name, const char *failure, int error)
{
   const int reading = reload(app, name);

   if (error != 0) {
      show_error(app, failure, error);
   } else if (reading != 0) {
      show_error(app, "The folder could not be read again.", reading);
   } else {
      app->screen = FM_SCREEN_LIST;
   }
}

static void
delete_selected(fm_app *app)
{
   char path[FM_PATH_MAX];
   int error = fm_join(path, app->path, current(app)->name);
   fm_work work = start_work(app, "Deleting");

   if (error == 0) {
      error = fm_delete(path, current(app)->folder, &work);
   }
   if (error == 0 || work.files + work.folders > 0) {
      forget_clip(app, path);
   }
   finish(app, NULL,
          work.files + work.folders > 0 ? "Only a part of it was deleted."
                                        : "It was not deleted.", error);
}

static void
paste(fm_app *app)
{
   char to[FM_PATH_MAX];
   char name[FM_PATH_MAX];
   int error;

   strcpy(name, last_part(app->clip));
   error = fm_join(to, app->path, name);
   if (app->clip_move) {
      if (error == 0) {
         error = fm_move(app->clip, to);
      }
      if (error == 0) {
         app->clip[0] = '\0';
      }
      finish(app, name, "It was not moved.", error);
      return;
   }
   fm_work work = start_work(app, "Copying");
   if (error == 0) {
      error = fm_copy(app->clip, to, &work);
   }
   finish(app, name, "It was not copied.", error);
}

static void
open_keyboard(fm_app *app, bool new_folder)
{
   app->naming_folder = new_folder;
   app->name[0] = '\0';
   app->key_row = 0;
   app->key_column = 0;
   app->shift = false;
   if (!new_folder) {
      const char *name = current(app)->name;
      if (strlen(name) >= sizeof(app->name)) {
         show_error(app, "It cannot be renamed here.", ENAMETOOLONG);
         return;
      }
      strcpy(app->name, name);
   }
   app->screen = FM_SCREEN_KEYBOARD;
}

static void
name_done(fm_app *app)
{
   char from[FM_PATH_MAX];
   char to[FM_PATH_MAX];
   int error;

   /* FAT drops spaces and dots at the end. */
   size_t length = strlen(app->name);
   while (length > 0 && (app->name[length - 1u] == ' ' || app->name[length - 1u] == '.')) {
      app->name[--length] = '\0';
   }
   if (length == 0) {
      return; /* nothing to call it: keep typing */
   }
   error = fm_join(to, app->path, app->name);
   if (app->naming_folder) {
      if (error == 0) {
         error = fm_make_folder(to);
      }
      finish(app, app->name, "The folder was not made.", error);
      return;
   }
   if (strcmp(app->name, current(app)->name) == 0) {
      app->screen = FM_SCREEN_LIST;
      return;
   }
   if (error == 0) {
      error = fm_join(from, app->path, current(app)->name);
   }
   if (error == 0) {
      error = fm_move(from, to);
   }
   if (error == 0) {
      forget_clip(app, from);
   }
   finish(app, error == 0 ? app->name : NULL, "It was not renamed.", error);
}

static void
erase(fm_app *app)
{
   size_t length = strlen(app->name);

   while (length > 0) {
      const unsigned char last = (unsigned char) app->name[--length];
      app->name[length] = '\0';
      if ((last & 0xC0u) != 0x80u) {
         break; /* the whole of a UTF-8 character */
      }
   }
}

static void
type(fm_app *app, char character)
{
   const size_t length = strlen(app->name);

   if (length + 1u < sizeof(app->name)) {
      app->name[length] = character;
      app->name[length + 1u] = '\0';
   }
}

/* --- Buttons --- */

static void
press_list(fm_app *app, unsigned buttons)
{
   const size_t last = app->list.count ? app->list.count - 1u : 0;

   if (buttons & FM_UP) {
      app->selected = app->selected > 0 ? app->selected - 1u : last;
   } else if (buttons & FM_DOWN) {
      app->selected = app->selected < last ? app->selected + 1u : 0;
   } else if (buttons & FM_LEFT) {
      app->selected = app->selected > LIST_ROWS ? app->selected - LIST_ROWS : 0;
   } else if (buttons & FM_RIGHT) {
      app->selected = app->selected + LIST_ROWS < last ? app->selected + LIST_ROWS : last;
   } else if (buttons & FM_A) {
      open_selected(app);
      return;
   } else if (buttons & FM_B) {
      go_up(app);
      return;
   } else if (buttons & FM_PLUS) {
      open_menu(app);
      return;
   }
   keep_visible(app);
}

static void
press_menu(fm_app *app, unsigned buttons)
{
   if (buttons & FM_UP) {
      app->menu_selected = (app->menu_selected + app->menu_count - 1u) % app->menu_count;
   } else if (buttons & FM_DOWN) {
      app->menu_selected = (app->menu_selected + 1u) % app->menu_count;
   } else if (buttons & (FM_B | FM_PLUS)) {
      app->screen = FM_SCREEN_LIST;
   } else if (buttons & FM_A) {
      const fm_action action = app->menu[app->menu_selected];

      switch (action) {
      case FM_ACTION_COPY:
      case FM_ACTION_MOVE:
         app->screen = FM_SCREEN_LIST;
         app->clip_move = action == FM_ACTION_MOVE;
         if (fm_join(app->clip, app->path, current(app)->name) != 0) {
            app->clip[0] = '\0';
            show_error(app, "It cannot be used here.", ENAMETOOLONG);
         }
         break;
      case FM_ACTION_PASTE:
         paste(app);
         break;
      case FM_ACTION_RENAME:
         open_keyboard(app, false);
         break;
      case FM_ACTION_DELETE:
         ask_delete(app);
         break;
      default:
         open_keyboard(app, true);
         break;
      }
   }
}

static void
press_keyboard(fm_app *app, unsigned buttons)
{
   const bool words = app->key_row == KEY_ROWS - 1u;
   const unsigned columns = words ? (unsigned) KEY_WORDS : KEY_COLUMNS;

   if (buttons & (FM_UP | FM_DOWN)) {
      app->key_row = (app->key_row + (buttons & FM_UP ? KEY_ROWS - 1u : 1u)) % KEY_ROWS;
      /* The words are wider than the letters. */
      if (app->key_row == KEY_ROWS - 1u) {
         app->key_column = app->key_column * KEY_WORDS / KEY_COLUMNS;
      } else if (words) {
         app->key_column = app->key_column * KEY_COLUMNS / KEY_WORDS;
      }
   } else if (buttons & FM_LEFT) {
      app->key_column = (app->key_column + columns - 1u) % columns;
   } else if (buttons & FM_RIGHT) {
      app->key_column = (app->key_column + 1u) % columns;
   } else if (buttons & FM_B) {
      if (app->name[0] == '\0') {
         app->screen = FM_SCREEN_LIST;
      }
      erase(app);
   } else if (buttons & FM_PLUS) {
      name_done(app);
   } else if (buttons & FM_A) {
      if (!words) {
         type(app, k_keys[app->shift][app->key_row][app->key_column]);
         return;
      }
      switch (app->key_column) {
      case KEY_SPACE:
         type(app, ' ');
         break;
      case KEY_SHIFT:
         app->shift = !app->shift;
         break;
      case KEY_ERASE:
         erase(app);
         break;
      case KEY_DONE:
         name_done(app);
         break;
      default:
         app->screen = FM_SCREEN_LIST;
         break;
      }
   }
}

void
fm_app_press(fm_app *app, unsigned buttons)
{
   if (buttons & FM_HOME) {
      app->quit = true;
      return;
   }
   switch (app->screen) {
   case FM_SCREEN_LIST:
      press_list(app, buttons);
      break;
   case FM_SCREEN_MENU:
      press_menu(app, buttons);
      break;
   case FM_SCREEN_CONFIRM:
      if (buttons & (FM_UP | FM_DOWN | FM_LEFT | FM_RIGHT)) {
         app->confirm_yes = !app->confirm_yes;
      } else if (buttons & FM_B) {
         app->screen = FM_SCREEN_LIST;
      } else if (buttons & FM_A) {
         if (app->confirm_yes) {
            delete_selected(app);
         } else {
            app->screen = FM_SCREEN_LIST;
         }
      }
      break;
   case FM_SCREEN_KEYBOARD:
      press_keyboard(app, buttons);
      break;
   case FM_SCREEN_MESSAGE:
      if (buttons & (FM_A | FM_B)) {
         app->screen = FM_SCREEN_LIST;
      }
      break;
   case FM_SCREEN_WORKING:
      break;
   }
}

void
fm_app_init(fm_app *app, const char *root)
{
   memset(app, 0, sizeof(*app));
   snprintf(app->root, sizeof(app->root), "%s", root);
   snprintf(app->path, sizeof(app->path), "%s", root);
   const int error = reload(app, NULL);
   if (error != 0) {
      show_error(app, "The card could not be opened.", error);
   }
}

void
fm_app_free(fm_app *app)
{
   fm_list_free(&app->list);
}
