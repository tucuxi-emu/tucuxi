/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "app.h"

/*
 * Each test gets a card of its own:
 *
 *   Apps/game/boot.dol   100000 bytes
 *   Apps/game/data/a.txt "a"
 *   empty/
 *   notes.txt            "notes"
 */
typedef struct card
{
   char root[64];
   fm_app app;
} card;

static const char *
at(const card *c, const char *path)
{
   static char paths[4][FM_PATH_MAX];
   static unsigned next;
   char *out = paths[next++ % 4u];

   snprintf(out, FM_PATH_MAX, "%s/%s", c->root, path);
   return out;
}

static void
write_file(const card *c, const char *path, const char *text, size_t size)
{
   FILE *file = fopen(at(c, path), "wb");

   WII_CHECK(file != NULL);
   for (size_t i = 0; file && i < size; i++) {
      fputc(text[i % strlen(text)], file);
   }
   if (file) {
      fclose(file);
   }
}

static void
setup(card *c)
{
   strcpy(c->root, "/tmp/tucuxi-fm-XXXXXX");
   WII_CHECK(mkdtemp(c->root) != NULL);
   WII_CHECK(mkdir(at(c, "Apps"), 0777) == 0);
   WII_CHECK(mkdir(at(c, "Apps/game"), 0777) == 0);
   WII_CHECK(mkdir(at(c, "Apps/game/data"), 0777) == 0);
   WII_CHECK(mkdir(at(c, "empty"), 0777) == 0);
   write_file(c, "Apps/game/boot.dol", "0123456", 100000);
   write_file(c, "Apps/game/data/a.txt", "a", 1);
   write_file(c, "notes.txt", "notes", 5);
   fm_app_init(&c->app, c->root);
}

static void
teardown(card *c)
{
   fm_work work = { 0 };

   fm_app_free(&c->app);
   WII_CHECK(fm_delete(c->root, true, &work) == 0);
}

static bool
exists(const card *c, const char *path)
{
   struct stat info;
   return stat(at(c, path), &info) == 0;
}

static bool
same_file(const card *c, const char *a, const char *b)
{
   FILE *x = fopen(at(c, a), "rb");
   FILE *y = fopen(at(c, b), "rb");
   bool same = x && y;
   int one = 0;

   while (same && one != EOF) {
      one = fgetc(x);
      same = one == fgetc(y);
   }
   if (x) {
      fclose(x);
   }
   if (y) {
      fclose(y);
   }
   return same;
}

/* Whether the screen shows @p text. */
static bool
shows(card *c, const char *text)
{
   char line[FM_COLUMNS + 1];

   fm_app_draw(&c->app);
   for (int row = 0; row < FM_ROWS; row++) {
      for (int column = 0; column < FM_COLUMNS; column++) {
         line[column] = c->app.cells[row][column].character;
      }
      line[FM_COLUMNS] = '\0';
      if (strstr(line, text)) {
         return true;
      }
   }
   return false;
}

static void
choose(card *c, const char *name)
{
   for (size_t i = 0; i < c->app.list.count; i++) {
      if (strcmp(c->app.list.entries[c->app.selected].name, name) == 0) {
         return;
      }
      fm_app_press(&c->app, FM_DOWN);
   }
   WII_CHECK(!"no such entry");
}

static void
act(card *c, fm_action action)
{
   fm_app_press(&c->app, FM_PLUS);
   WII_CHECK(c->app.screen == FM_SCREEN_MENU);
   for (unsigned i = 0; i < c->app.menu_count; i++) {
      if (c->app.menu[c->app.menu_selected] == action) {
         fm_app_press(&c->app, FM_A);
         return;
      }
      fm_app_press(&c->app, FM_DOWN);
   }
   WII_CHECK(!"no such action");
}

/* Type lower-case letters by moving over the keyboard. */
static void
type_letters(card *c, const char *letters)
{
   for (; *letters; letters++) {
      const unsigned index = (unsigned) (*letters - 'a');
      while (c->app.key_row != index / 13u) {
         fm_app_press(&c->app, FM_DOWN);
      }
      while (c->app.key_column != index % 13u) {
         fm_app_press(&c->app, FM_RIGHT);
      }
      fm_app_press(&c->app, FM_A);
   }
}

WII_TEST(fm_lists_folders_first_and_walks_them)
{
   card c;
   setup(&c);
   WII_CHECK_U32((uint32_t) c.app.list.count, 3);
   WII_CHECK(strcmp(c.app.list.entries[0].name, "Apps") == 0);
   WII_CHECK(strcmp(c.app.list.entries[1].name, "empty") == 0);
   WII_CHECK(strcmp(c.app.list.entries[2].name, "notes.txt") == 0);
   WII_CHECK(shows(&c, "Apps/") && shows(&c, "1 of 3"));
   fm_app_press(&c.app, FM_UP); /* round to the last */
   WII_CHECK(shows(&c, "> notes.txt") && shows(&c, "5 bytes"));

   choose(&c, "empty");
   fm_app_press(&c.app, FM_A);
   WII_CHECK(shows(&c, "this folder is empty"));
   fm_app_press(&c.app, FM_UP | FM_A); /* nothing to choose or open */
   fm_app_press(&c.app, FM_A);
   fm_app_press(&c.app, FM_RIGHT);
   fm_app_press(&c.app, FM_B);
   WII_CHECK(shows(&c, "> empty/")); /* back on the folder it came from */
   fm_app_press(&c.app, FM_B); /* the top folder stays */
   WII_CHECK(strcmp(c.app.path, c.root) == 0);
   teardown(&c);
}

WII_TEST(fm_goes_back_to_a_root_that_ends_in_a_slash)
{
   card c;
   setup(&c);
   fm_app_free(&c.app);
   fm_app_init(&c.app, at(&c, "")); /* like "sd:/" */
   choose(&c, "Apps");
   fm_app_press(&c.app, FM_A);
   WII_CHECK(strcmp(c.app.path, at(&c, "Apps")) == 0);
   fm_app_press(&c.app, FM_B);
   WII_CHECK(strcmp(c.app.path, at(&c, "")) == 0);
   fm_app_press(&c.app, FM_B);
   WII_CHECK(strcmp(c.app.path, at(&c, "")) == 0);
   teardown(&c);
}

WII_TEST(fm_scrolls_a_long_folder)
{
   card c;
   char name[32];
   setup(&c);
   for (int i = 0; i < 40; i++) {
      snprintf(name, sizeof(name), "empty/file%02d", i);
      write_file(&c, name, "x", 1);
   }
   choose(&c, "empty");
   fm_app_press(&c.app, FM_A);
   WII_CHECK(shows(&c, "file15") && !shows(&c, "file16"));
   fm_app_press(&c.app, FM_RIGHT);
   WII_CHECK(shows(&c, "> file16") && !shows(&c, "file00"));
   fm_app_press(&c.app, FM_RIGHT);
   fm_app_press(&c.app, FM_RIGHT);
   WII_CHECK(shows(&c, "> file39") && shows(&c, "40 of 40"));
   fm_app_press(&c.app, FM_DOWN);
   WII_CHECK(shows(&c, "> file00"));
   teardown(&c);
}

WII_TEST(fm_copies_a_folder_with_all_it_holds)
{
   card c;
   setup(&c);
   choose(&c, "Apps");
   act(&c, FM_ACTION_COPY);
   WII_CHECK(shows(&c, "Copy \"Apps\""));
   choose(&c, "empty");
   fm_app_press(&c.app, FM_A);
   act(&c, FM_ACTION_PASTE);
   WII_CHECK(c.app.screen == FM_SCREEN_LIST && shows(&c, "> Apps/"));
   WII_CHECK(same_file(&c, "Apps/game/boot.dol", "empty/Apps/game/boot.dol"));
   WII_CHECK(same_file(&c, "Apps/game/data/a.txt", "empty/Apps/game/data/a.txt"));

   /* Again: it is there, so nothing happens to it. */
   write_file(&c, "empty/Apps/mine", "x", 1);
   act(&c, FM_ACTION_PASTE);
   WII_CHECK(shows(&c, "It was not copied.") && shows(&c, "already something"));
   WII_CHECK(exists(&c, "empty/Apps/mine"));
   fm_app_press(&c.app, FM_A);
   WII_CHECK(c.app.screen == FM_SCREEN_LIST);
   teardown(&c);
}

WII_TEST(fm_refuses_to_put_a_folder_into_itself)
{
   card c;
   setup(&c);
   for (int move = 0; move < 2; move++) {
      choose(&c, "Apps");
      act(&c, move ? FM_ACTION_MOVE : FM_ACTION_COPY);
      fm_app_press(&c.app, FM_A);
      fm_app_press(&c.app, FM_A); /* Apps/game */
      act(&c, FM_ACTION_PASTE);
      WII_CHECK(shows(&c, "cannot go into itself"));
      WII_CHECK(!exists(&c, "Apps/game/Apps"));
      fm_app_press(&c.app, FM_A);
      fm_app_press(&c.app, FM_B);
      fm_app_press(&c.app, FM_B);
   }
   WII_CHECK(!fm_path_within("sd:/apps2", "sd:/apps"));
   WII_CHECK(fm_path_within("sd:/APPS/x", "sd:/apps") && fm_path_within("sd:/a", "sd:/"));
   teardown(&c);
}

WII_TEST(fm_moves_and_never_overwrites)
{
   card c;
   setup(&c);
   write_file(&c, "empty/notes.txt", "other", 5);
   choose(&c, "notes.txt");
   act(&c, FM_ACTION_MOVE);
   choose(&c, "empty");
   fm_app_press(&c.app, FM_A);
   act(&c, FM_ACTION_PASTE);
   WII_CHECK(shows(&c, "It was not moved."));
   WII_CHECK(exists(&c, "notes.txt") && !same_file(&c, "notes.txt", "empty/notes.txt"));
   fm_app_press(&c.app, FM_A);
   fm_app_press(&c.app, FM_B);

   choose(&c, "Apps");
   fm_app_press(&c.app, FM_A);
   act(&c, FM_ACTION_PASTE);
   WII_CHECK(!exists(&c, "notes.txt") && exists(&c, "Apps/notes.txt"));
   WII_CHECK(c.app.clip[0] == '\0'); /* moved once */
   teardown(&c);
}

WII_TEST(fm_delete_asks_first)
{
   card c;
   setup(&c);
   choose(&c, "Apps");
   act(&c, FM_ACTION_COPY);
   act(&c, FM_ACTION_DELETE);
   WII_CHECK(shows(&c, "Delete \"Apps\"?") && shows(&c, "2 files and 2 folders"));
   fm_app_press(&c.app, FM_A); /* No is chosen */
   WII_CHECK(c.app.screen == FM_SCREEN_LIST && exists(&c, "Apps/game/boot.dol"));
   act(&c, FM_ACTION_DELETE);
   fm_app_press(&c.app, FM_RIGHT);
   fm_app_press(&c.app, FM_B);
   WII_CHECK(exists(&c, "Apps"));
   act(&c, FM_ACTION_DELETE);
   fm_app_press(&c.app, FM_RIGHT);
   fm_app_press(&c.app, FM_A);
   WII_CHECK(!exists(&c, "Apps") && exists(&c, "empty") && exists(&c, "notes.txt"));
   WII_CHECK(c.app.clip[0] == '\0'); /* nothing left to paste */
   teardown(&c);
}

WII_TEST(fm_names_with_the_keyboard)
{
   card c;
   setup(&c);
   act(&c, FM_ACTION_NEW_FOLDER);
   fm_app_press(&c.app, FM_PLUS); /* no name yet */
   WII_CHECK(c.app.screen == FM_SCREEN_KEYBOARD);
   type_letters(&c, "romsx");
   fm_app_press(&c.app, FM_B);
   WII_CHECK(shows(&c, "roms_"));
   fm_app_press(&c.app, FM_PLUS);
   WII_CHECK(exists(&c, "roms") && shows(&c, "> roms/"));

   act(&c, FM_ACTION_RENAME);
   type_letters(&c, "z");
   fm_app_press(&c.app, FM_PLUS);
   WII_CHECK(!exists(&c, "roms") && exists(&c, "romsz"));

   /* A name that is taken. */
   act(&c, FM_ACTION_NEW_FOLDER);
   type_letters(&c, "empty");
   fm_app_press(&c.app, FM_PLUS);
   WII_CHECK(shows(&c, "The folder was not made."));
   fm_app_press(&c.app, FM_A);

   /* B on an empty name leaves. */
   act(&c, FM_ACTION_NEW_FOLDER);
   fm_app_press(&c.app, FM_B);
   WII_CHECK(c.app.screen == FM_SCREEN_LIST);
   teardown(&c);
}

WII_TEST(fm_erases_and_shows_whole_characters)
{
   card c;
   setup(&c);
   write_file(&c, "empty/caf\xC3\xA9", "x", 1);
   choose(&c, "empty");
   fm_app_press(&c.app, FM_A);
   WII_CHECK(shows(&c, "> caf? "));
   act(&c, FM_ACTION_RENAME);
   /* macOS may store the accent apart; erase down to "caf" either way. */
   while (strlen(c.app.name) > 3u) {
      fm_app_press(&c.app, FM_B);
   }
   WII_CHECK(strncmp(c.app.name, "caf", 3) == 0);
   fm_app_press(&c.app, FM_PLUS);
   WII_CHECK(exists(&c, "empty/caf"));
   teardown(&c);
}

typedef struct stopper
{
   unsigned after;
   unsigned calls;
} stopper;

static bool
stop(void *ctx, fm_app *app)
{
   stopper *s = ctx;
   fm_app_draw(app);
   return ++s->calls <= s->after;
}

/* Stop a copy after each number of steps: nothing half-copied stays. */
WII_TEST(fm_stopped_copy_leaves_nothing)
{
   for (unsigned after = 0; after < 20; after++) {
      card c;
      stopper s = { after, 0 };
      setup(&c);
      c.app.working = stop;
      c.app.ctx = &s;
      choose(&c, "Apps");
      act(&c, FM_ACTION_COPY);
      choose(&c, "empty");
      fm_app_press(&c.app, FM_A);
      act(&c, FM_ACTION_PASTE);
      if (c.app.screen == FM_SCREEN_MESSAGE) {
         WII_CHECK(shows(&c, "Stopped.") && !exists(&c, "empty/Apps"));
      } else {
         WII_CHECK(same_file(&c, "Apps/game/boot.dol", "empty/Apps/game/boot.dol"));
         WII_CHECK(after >= 5);
      }
      WII_CHECK(exists(&c, "Apps/game/data/a.txt"));
      teardown(&c);
   }
}

WII_TEST(fm_reports_a_card_it_cannot_open)
{
   card c;
   fm_app_init(&c.app, "/tmp/tucuxi-fm-does-not-exist");
   strcpy(c.root, "");
   WII_CHECK(shows(&c, "The card could not be opened."));
   fm_app_press(&c.app, FM_A);
   fm_app_press(&c.app, FM_DOWN);
   fm_app_press(&c.app, FM_HOME);
   WII_CHECK(c.app.quit);
   fm_app_free(&c.app);
}

WII_TEST(fm_long_paths_and_names_stay_in_bounds)
{
   card c;
   char name[201];
   setup(&c);
   memset(name, 'n', 200);
   name[200] = '\0';
   WII_CHECK(mkdir(at(&c, name), 0777) == 0);
   fm_app_free(&c.app);
   fm_app_init(&c.app, c.root);
   choose(&c, name);
   WII_CHECK(shows(&c, "nnn..."));
   act(&c, FM_ACTION_RENAME);
   WII_CHECK(shows(&c, "It cannot be renamed here."));
   fm_app_press(&c.app, FM_A);
   act(&c, FM_ACTION_DELETE);
   WII_CHECK(shows(&c, "nnn...\"?"));
   fm_app_press(&c.app, FM_B);
   fm_app_press(&c.app, FM_A);
   WII_CHECK(shows(&c, "...nnn"));

   char folder[FM_PATH_MAX];
   char out[FM_PATH_MAX];
   memset(folder, 'd', sizeof(folder));
   folder[FM_PATH_MAX - 2u] = '\0';
   WII_CHECK(fm_join(out, folder, "x") == ENAMETOOLONG);
   teardown(&c);
}
