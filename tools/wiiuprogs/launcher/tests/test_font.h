/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file test_font.h
 * @brief A font for tests: every character is half the text size wide.
 */
#pragma once

#include "vm/font.h"

static inline float
test_font_advance(vm_font *font, uint32_t code)
{
   (void) font;
   (void) code;
   return 0.5f;
}

static inline bool
test_font_glyph(vm_font *font, uint32_t code, uint32_t pixels, bool bold, vm_glyph *glyph)
{
   (void) font;
   (void) bold;
   const vm_glyph drawn = { { 0.5f, 0.5f, 0.6f, 0.6f }, 0.0f, (float) pixels * 0.7f,
                            code == ' ' ? 0.0f : (float) pixels * 0.5f, (float) pixels * 0.7f };
   *glyph = drawn;
   return true;
}

static vm_font s_font = { test_font_advance, test_font_glyph, 0.0f, 0.0f };
