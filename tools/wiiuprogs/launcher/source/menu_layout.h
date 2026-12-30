/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file menu_layout.h
 * @brief Where things are in the menu's 1280x720 picture, shared by the
 *        input (menu.c) and the drawing (menu_draw.c).
 *
 * Everything that matters stays 48 units from the sides and 24 from the top
 * and bottom, for TVs that cut the picture's edges.
 */
#pragma once

#include "menu.h"
#include "vm/canvas.h"

/** The tabs, in the header at the right. */
#define MENU_TAB_STEP 174.0f
#define MENU_TAB_WIDTH 164.0f
static const vm_area menu_tab_bar = { 680.0f, 28.0f, 512.0f, 48.0f };
_Static_assert(MENU_TABS == 3, "the bar holds all the tabs");

/** The part of the picture the rows scroll in. */
static const vm_area menu_list_area = { 0.0f, 118.0f, 1280.0f, 494.0f };
/** A row's height, and the space to the next. A channel's row has room for its
 *  picture. */
#define MENU_ROW_GAP 11.0f
static inline float
menu_row_height(menu_tab tab)
{
   return tab != MENU_TAB_SD ? (float) MENU_PICTURE_HEIGHT + 14.0f : 86.0f;
}
static inline float
menu_row_step(menu_tab tab)
{
   return menu_row_height(tab) + MENU_ROW_GAP;
}
/** Clear space above the first row and under the last. */
#define MENU_LIST_MARGIN 10.0f
#define MENU_ROW_LEFT 64.0f
#define MENU_ROW_WIDTH 1128.0f

/** Width of the label that says how well an app runs. */
#define MENU_RATING_WIDTH 116.0f

/** The details, with their description and buttons. */
static const vm_area menu_panel = { 140.0f, 92.0f, 1000.0f, 536.0f };
static const vm_area menu_description = { 188.0f, 284.0f, 904.0f, 224.0f };
#define MENU_LINE_STEP 32.0f
/** One of the details' buttons: two for a WAD, else three. */
static inline vm_area
menu_button_area(menu_tab tab, menu_button button)
{
   const bool wad = tab == MENU_PAGE_WADS;
   const float width = wad ? 440.0f : 285.0f;
   const float place = wad && button == MENU_BUTTON_BACK ? 1.0f : (float) button;
   const vm_area area = { 188.0f + place * (width + 24.5f), 532.0f, width, 68.0f };
   return area;
}

/** The settings, in the same panel: rows that scroll, and a line of help. */
static const vm_area menu_settings_area = { 164.0f, 172.0f, 952.0f, 384.0f };
#define MENU_SETTING_STEP 48.0f
#define MENU_SETTING_LEFT 188.0f
#define MENU_SETTING_WIDTH 904.0f
/** The arrows beside a value, and what is between them. */
#define MENU_ARROW_WIDTH 64.0f
#define MENU_VALUE_LEFT 700.0f
#define MENU_VALUE_WIDTH 392.0f
#define MENU_HELP_Y 594.0f

/** Top of a setting's row, from the top of the first heading. */
static inline float
menu_setting_top(uint32_t setting)
{
   uint32_t rows = setting;
   for (uint32_t key = 0; key <= setting; key++) {
      rows += wii_config_heading(key) ? 1u : 0u;
   }
   return (float) rows * MENU_SETTING_STEP;
}

/** The hints under the list; those for B and Y can be touched. */
#define MENU_HINTS_Y 668.0f
static const vm_area menu_rescan_hint = { 420.0f, 636.0f, 190.0f, 64.0f };
/** On the NAND tab: opens the WAD page. */
static const vm_area menu_add_hint = { 830.0f, 636.0f, 208.0f, 64.0f };
