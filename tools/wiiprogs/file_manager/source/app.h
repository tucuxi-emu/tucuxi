/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file app.h
 * @brief The file manager's screens: button presses in, a grid of characters
 *        out. Portable, so the host tests press buttons and read the screen.
 */
#pragma once

#include "files.h"

#define FM_COLUMNS 70
#define FM_ROWS 25
/** @brief Longest name that can be typed, with its terminator. */
#define FM_NAME_MAX 128u

/** @brief Buttons, as a mask. */
enum
{
   FM_UP = 1 << 0,
   FM_DOWN = 1 << 1,
   FM_LEFT = 1 << 2,
   FM_RIGHT = 1 << 3,
   FM_A = 1 << 4,
   FM_B = 1 << 5,
   FM_PLUS = 1 << 6,
   FM_HOME = 1 << 7
};

/** @brief ANSI colours. */
enum
{
   FM_BLACK,
   FM_RED,
   FM_GREEN,
   FM_YELLOW,
   FM_BLUE,
   FM_MAGENTA,
   FM_CYAN,
   FM_WHITE
};

typedef struct fm_cell
{
   char character;
   uint8_t colour;
   uint8_t background;
} fm_cell;

typedef enum fm_screen
{
   FM_SCREEN_LIST,
   FM_SCREEN_MENU,
   FM_SCREEN_CONFIRM, /**< Delete? */
   FM_SCREEN_KEYBOARD,
   FM_SCREEN_MESSAGE,
   FM_SCREEN_WORKING /**< Only while an operation runs. */
} fm_screen;

typedef enum fm_action
{
   FM_ACTION_COPY,
   FM_ACTION_MOVE,
   FM_ACTION_PASTE,
   FM_ACTION_RENAME,
   FM_ACTION_DELETE,
   FM_ACTION_NEW_FOLDER,
   FM_ACTION_COUNT
} fm_action;

typedef struct fm_app
{
   fm_cell cells[FM_ROWS][FM_COLUMNS]; /**< The picture, after @ref fm_app_draw. */
   fm_screen screen;
   bool quit; /**< HOME was pressed. */

   char root[FM_PATH_MAX]; /**< The card, such as "sd:/". */
   char path[FM_PATH_MAX]; /**< The folder shown. */
   fm_list list;
   size_t selected;
   size_t top; /**< First entry shown. */

   fm_action menu[FM_ACTION_COUNT];
   unsigned menu_count;
   unsigned menu_selected;

   char clip[FM_PATH_MAX]; /**< What Paste takes; empty for nothing. */
   bool clip_move;

   bool confirm_yes;
   bool naming_folder; /**< The keyboard names a new folder, not a rename. */
   char name[FM_NAME_MAX];
   unsigned key_row;
   unsigned key_column;
   bool shift;

   char text[3][FM_COLUMNS]; /**< Lines of a message, question or progress. */

   /** Called while an operation runs, with the picture drawn when it wants
    *  one through @ref fm_app_draw; false stops the operation. May be NULL. */
   bool (*working)(void *ctx, struct fm_app *app);
   void *ctx;
} fm_app;

/** @brief Start at the card's top folder. */
void
fm_app_init(fm_app *app, const char *root);

void
fm_app_free(fm_app *app);

/** @brief Handle newly pressed buttons (FM_UP, ...). */
void
fm_app_press(fm_app *app, unsigned buttons);

/** @brief Draw the current screen into fm_app::cells. */
void
fm_app_draw(fm_app *app);
