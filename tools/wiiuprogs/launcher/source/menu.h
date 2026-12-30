/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file menu.h
 * @brief The menu itself: what is selected, what a button or a touch does and
 *        what is drawn, without any Wii U call.
 *
 * main.c gives it the programs, the state of the buttons and the time, does
 * what menu_update() asks for, and draws the canvas menu_draw() fills. The
 * host tests and the preview (../tests) use it the same way.
 *
 * Positions are in a 1280x720 picture shown whole on both screens, which is
 * also the touchscreen's calibrated resolution.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "compat.h"
#include "vm/canvas.h"
#include "wii/config.h"

/** @brief Size of the picture the menu is laid out in. */
#define MENU_WIDTH 1280.0f
#define MENU_HEIGHT 720.0f
/** @brief Icon size, as in the Homebrew Channel's app folders. */
#define MENU_ICON_WIDTH 128u
#define MENU_ICON_HEIGHT 48u
/** @brief Size of a channel's picture, as in the Wii Menu. */
#define MENU_PICTURE_WIDTH 170u
#define MENU_PICTURE_HEIGHT 96u
/** @brief Most lines kept of a long description. */
#define MENU_DESCRIPTION_LINES 200u
/** @brief Longest status or message at the top. */
#define MENU_MESSAGE_SIZE 256u

/** @brief Buttons, as the menu uses them. */
enum
{
   MENU_UP = 1u << 0,
   MENU_DOWN = 1u << 1,
   MENU_LEFT = 1u << 2,
   MENU_RIGHT = 1u << 3,
   MENU_ACCEPT = 1u << 4, /**< A. */
   MENU_CANCEL = 1u << 5, /**< B. */
   MENU_QUICK = 1u << 6,  /**< + (or X): start without the details. */
   MENU_PAGE_UP = 1u << 7,   /**< ZL: several rows at once. */
   MENU_PAGE_DOWN = 1u << 8, /**< ZR. */
   MENU_TAB_LEFT = 1u << 9,  /**< L: as left in the list. */
   MENU_TAB_RIGHT = 1u << 10, /**< R. */
   MENU_ADD = 1u << 11, /**< Y (- on a Wii Remote): add channels; reset a setting. */
};
/** @brief The buttons that repeat while held. */
#define MENU_DIRECTIONS                                                                    \
   (MENU_UP | MENU_DOWN | MENU_LEFT | MENU_RIGHT | MENU_PAGE_UP | MENU_PAGE_DOWN)

/** @brief The tabs, from left to right. */
typedef enum menu_tab
{
   MENU_TAB_NAND = 0, /**< Channels installed in the Wii's NAND. */
   MENU_TAB_SD,       /**< Homebrew: apps on the Wii's SD card, then .dol files. */
   MENU_TAB_DISCS,    /**< Images of discs. */
   MENU_TABS,
   /** The WADs that can be installed: a page that the NAND tab opens, in the
    *  place of its list. */
   MENU_PAGE_WADS = MENU_TABS,
   MENU_LISTS
} menu_tab;

/** @brief What the controllers did since the last frame. */
typedef struct menu_input
{
   uint32_t pressed; /**< Buttons that went down (MENU_UP, ...). */
   uint32_t held;    /**< Buttons that are down now. */
   bool touching;    /**< A finger is on the GamePad's screen. */
   float touch_x;    /**< Where, in the 1280x720 picture. */
   float touch_y;
} menu_input;

/** @brief One program in the list. The strings stay the caller's. */
typedef struct menu_item
{
   const char *name;
   const char *version;     /**< These four may be empty. */
   const char *author;
   const char *summary;     /**< One line. */
   const char *description; /**< Several lines, for the details. */
   const char *location;    /**< Path shown in the details; tells items apart. */
   const compat_entry *rating; /**< How well it runs, or NULL for not shown. */
   menu_tab tab;            /**< Where it is listed. */
   bool app;                /**< An app folder, whose icon can be loaded. */
   bool channel;            /**< A channel, whose picture can be loaded. */
   const char *action;      /**< The details' first button; NULL: "Start". */
   bool has_icon;           /**< `icon_uv` holds its icon. */
   float icon_uv[4];        /**< In the image texture (vm_canvas_image()). */
} menu_item;

/** @brief Which part of the menu has the buttons. */
typedef enum menu_view
{
   MENU_LIST = 0,
   MENU_DETAILS,
   MENU_SETTINGS,  /**< The selected program's settings, over its details. */
   MENU_STARTING,  /**< A program was chosen; nothing reacts any more. */
   MENU_INSTALLING /**< A channel is being installed; only B reacts. */
} menu_view;

/** @brief What the caller has to do after menu_update(). */
typedef enum menu_event
{
   MENU_NONE = 0,
   MENU_START, /**< Start the selected program, then menu_starting(). */
   MENU_RESCAN, /**< Read the SD card again, then menu_set_items(). */
   MENU_LIST_WADS, /**< The WAD page opened: look for them, menu_set_items(). */
   MENU_INSTALL, /**< Install the selected WAD, then menu_installing(). */
   MENU_STOP,    /**< Stop installing, then menu_failed(). */
   MENU_CONFIGURE, /**< Read the program's settings, then menu_settings(). */
   MENU_SAVE     /**< Its settings were changed and left: write `settings`. */
} menu_event;

/** @brief Something on the screen that can be touched. */
typedef enum menu_target_kind
{
   MENU_TARGET_NONE = 0,
   MENU_TARGET_ROW,    /**< Row `index` of the list. */
   MENU_TARGET_TAB,    /**< Tab `index`. */
   MENU_TARGET_START,  /**< The details' Start button. */
   MENU_TARGET_SETTINGS, /**< The details' Settings button. */
   MENU_TARGET_BACK,   /**< The details' Back button. */
   MENU_TARGET_SETTING, /**< Setting `index`. */
   MENU_TARGET_LESS,   /**< The arrow left of its value. */
   MENU_TARGET_MORE,   /**< The arrow right of it. */
   MENU_TARGET_OUTSIDE,/**< Beside the details. */
   MENU_TARGET_RESCAN, /**< The hint for B under the list. */
   MENU_TARGET_ADD     /**< The hint for Y under the channels. */
} menu_target_kind;

/** @brief A touched thing. */
typedef struct menu_target
{
   menu_target_kind kind;
   uint32_t index;
} menu_target;

/** @brief The details' buttons, from left to right. */
typedef enum menu_button
{
   MENU_BUTTON_START = 0,
   MENU_BUTTON_SETTINGS, /**< Not for a WAD. */
   MENU_BUTTON_BACK
} menu_button;

/** @brief One tab's part of the items, and where it was left. */
typedef struct menu_tab_state
{
   uint32_t first; /**< Its first item, in the whole list. */
   uint32_t count;
   uint32_t selected; /**< Counted from `first`. */
   float scroll;
} menu_tab_state;

/** @brief The menu's state. Set up with menu_init(). */
typedef struct menu
{
   const menu_item *all; /**< Every tab's items. */
   uint32_t total;
   menu_tab_state tabs[MENU_LISTS];
   menu_tab tab;         /**< The tab shown; the list below is its part. */
   float tab_highlight;  /**< Left edge of its mark, moving. */

   const menu_item *items;
   uint32_t count;
   uint32_t selected; /**< In `items`; see menu_selected(). */
   menu_view view;
   menu_button focused;     /**< In the details. */

   wii_config settings;     /**< The program's, being changed. */
   wii_config general;      /**< What it has without any of its own. */
   bool settings_changed;   /**< Since they were read or written. */
   uint32_t setting;        /**< The selected one: a key of wii/config.h. */
   float settings_scroll;   /**< Moving towards settings_scroll_target. */
   float settings_scroll_target;

   float scroll;            /**< Of the list, moving towards scroll_target. */
   float scroll_target;
   float highlight;         /**< Top of the selection bar in the list. */
   float details_scroll;    /**< Of the description. */
   float details_scroll_target;
   float details_shown;     /**< 0 hidden to 1 shown. */

   uint32_t repeat_button;  /**< Direction being repeated, or 0. */
   float repeat_wait;       /**< Seconds to its next repeat. */

   bool touching;           /**< A touch is under way. */
   bool dragging;           /**< It moved too far to be a tap. */
   float touch_start_y;
   float touch_x;           /**< Where the finger was last seen. */
   float touch_y;
   menu_target touched;     /**< What it started on. */

   double time;             /**< Seconds since the start, for the water. */
   const char *version;     /**< Shown beside the title, or NULL. */
   char status[MENU_MESSAGE_SIZE];  /**< What went wrong in the last scan. */
   char message[MENU_MESSAGE_SIZE]; /**< Last result; empty for none. */
   bool message_good;       /**< It says that something worked. */
   bool looking;            /**< The WADs are being read. */
   uint32_t percent;        /**< Of an install. */
   bool stopping;           /**< It was asked to stop. */
   char notice[MENU_MESSAGE_SIZE];  /**< What is being done; empty for none. */

   vm_text_line lines[MENU_DESCRIPTION_LINES]; /**< Wrapped description. */
   uint32_t line_count;
   const char *lines_of;    /**< The text they belong to. */
} menu;

/** @brief Start with an empty list. */
void
menu_init(menu *menu);

/**
 * @brief Give the menu its list. Closes the details.
 *
 * @param menu      The menu.
 * @param items     The programs, those of a tab together and in the order of
 *                  the tabs; must stay until the next call.
 * @param count     How many.
 * @param location  `location` of the item to select, in whichever tab, or
 *                  NULL. The tab and the selection otherwise stay as they
 *                  are; the first list opens at the first tab with anything.
 */
void
menu_set_items(menu *menu, const menu_item *items, uint32_t count, const char *location);

/** @brief The selected item's place in the whole list, or `total` for none. */
uint32_t
menu_selected(const menu *menu);

/** @brief Say that the items' texts or ratings changed, but not the list. */
void
menu_items_changed(menu *menu);

/** @brief Show that the selected program is starting; input is ignored. */
void
menu_starting(menu *menu);

/** @brief Show why nothing was started or installed, and take input again. */
void
menu_failed(menu *menu, const char *message);

/** @brief Show that the selected WAD is being installed; set `percent`. */
void
menu_installing(menu *menu);

/**
 * @brief Open the settings page for the selected program.
 *
 * @param menu      The menu.
 * @param settings  The program's settings.
 * @param general   Those it has without a file of its own.
 */
void
menu_settings(menu *menu, const wii_config *settings, const wii_config *general);

/** @brief Leave the WAD page with good news, and take input again. */
void
menu_installed(menu *menu, const char *message);

/**
 * @brief Move the menu on by one frame.
 *
 * @param menu     The menu.
 * @param input    The controllers.
 * @param seconds  Time since the last call.
 *
 * @return What the caller has to do.
 */
menu_event
menu_update(menu *menu, const menu_input *input, float seconds);

/** @brief What is at a point of the picture. */
menu_target
menu_hit(const menu *menu, float x, float y);

/**
 * @brief Turn a stick's position into directions.
 *
 * A direction starts at 0.6 and lasts until 0.4, so a stick resting near one
 * edge does not flicker; only the stronger axis counts.
 *
 * @param x         Right is positive, -1 to 1.
 * @param y         Up is positive.
 * @param previous  What the last call returned.
 */
uint32_t
menu_stick(float x, float y, uint32_t previous);

/** @brief The rows on the screen: first and one past the last. */
void
menu_visible_rows(const menu *menu, uint32_t *first, uint32_t *end);

/**
 * @brief Which icon to load next: the rows on the screen first, then the rest,
 *        with those of the other tabs.
 *
 * @param menu   The menu.
 * @param tried  For each item of the whole list, whether its icon was asked
 *               for already.
 *
 * @return An app or a channel without a tried icon, in the whole list, or
 *         `total` when there is none.
 */
uint32_t
menu_next_icon(const menu *menu, const bool *tried);

/** @brief Images the menu draws besides the icons, in the image texture. */
typedef struct menu_images
{
   bool has_logo;
   float logo_uv[4];
} menu_images;

/** @brief Draw the menu on a canvas (vm_canvas_begin() with MENU_WIDTH x
 *         MENU_HEIGHT units). Wraps the description when it is new. */
void
menu_draw(menu *menu, vm_canvas *canvas, const menu_images *images);
