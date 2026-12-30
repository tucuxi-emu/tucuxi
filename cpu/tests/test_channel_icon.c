/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "channel_test.h"
#include "wii/channel_icon.h"

static channel_bytes s_channel;
static uint8_t s_picture[WII_CHANNEL_ICON_BYTES];

static uint32_t
color_at(uint32_t x, uint32_t y)
{
   const uint8_t *p = s_picture + (y * WII_CHANNEL_ICON_WIDTH + x) * 4u;
   return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
}

WII_TEST(channel_icon_draws_the_moment_with_the_title)
{
   channel_make(&s_channel, "Test");
   WII_CHECK(wii_channel_icon_draw(s_channel.data, s_channel.size, s_picture));
   /* 40x20 around (85, 38): 10 above the middle, as up is positive. */
   WII_CHECK_U32(color_at(68, 30), 0xFF0000FFu);
   WII_CHECK_U32(color_at(102, 46), 0x0000FFFFu);
   WII_CHECK_U32(color_at(63, 38), 0x000000FFu);
   WII_CHECK_U32(color_at(107, 38), 0x000000FFu);
   WII_CHECK_U32(color_at(85, 26), 0x000000FFu);
   WII_CHECK_U32(color_at(85, 50), 0x000000FFu);
}

WII_TEST(channel_icon_leaves_the_picture_alone_without_an_icon)
{
   memset(s_picture, 0x5A, sizeof(s_picture));
   WII_CHECK(!wii_channel_icon_draw(NULL, 0, s_picture));
   WII_CHECK(!wii_channel_icon_draw((const uint8_t *) "no channel", 10, s_picture));
   channel_make(&s_channel, "Test");
   for (uint32_t size = 0; size < s_channel.size; size += 61u) {
      /* A copy of its own, so that a sanitizer sees a read past the end. */
      uint8_t *copy = malloc(size + 1u);
      WII_CHECK(copy != NULL);
      memcpy(copy, s_channel.data, size);
      WII_CHECK(!wii_channel_icon_draw(copy, size, s_picture));
      free(copy);
   }
   WII_CHECK_U32(s_picture[0], 0x5A);
}

WII_TEST(channel_icon_survives_damaged_bytes)
{
   static channel_bytes damaged;
   channel_make(&s_channel, "Test");
   uint32_t seed = 1;
   for (uint32_t i = 0; i < 400u; i++) {
      damaged = s_channel;
      for (int n = 0; n < 3; n++) {
         seed = seed * 1103515245u + 12345u;
         damaged.data[0x640u + (seed >> 8) % (s_channel.size - 0x640u)] = (uint8_t) (seed >> 24);
      }
      (void) wii_channel_icon_draw(damaged.data, damaged.size, s_picture);
   }
}
