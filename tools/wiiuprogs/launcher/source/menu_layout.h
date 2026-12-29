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

#include "vm/canvas.h"

/** The tabs, in the header at the right. */
#define MENU_TAB_STEP 206.0f
#define MENU_TAB_WIDTH 196.0f
static const vm_area menu_tab_bar = { 584.0f, 28.0f, 608.0f, 48.0f };

/** The part of the picture the rows scroll in. */
static const vm_area menu_list_area = { 0.0f, 118.0f, 1280.0f, 494.0f };
/** From one row's top to the next, and a row's height. */
#define MENU_ROW_STEP 97.0f
#define MENU_ROW_HEIGHT 86.0f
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
static const vm_area menu_start_button = { 188.0f, 532.0f, 440.0f, 68.0f };
static const vm_area menu_back_button = { 652.0f, 532.0f, 440.0f, 68.0f };

/** The hints under the list; the one for B can be touched. */
#define MENU_HINTS_Y 668.0f
static const vm_area menu_rescan_hint = { 420.0f, 636.0f, 190.0f, 64.0f };
