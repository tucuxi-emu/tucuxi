/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file channel_icon.h
 * @brief The picture a channel shows in the Wii Menu, as a still.
 *
 * A channel's first content is an archive with its icon: a layout of textured
 * rectangles and an animation that moves them. This draws one moment of it: the
 * one that looks most like a title, as many icons begin with an empty picture
 * or change between their title and a scene.
 *
 * Only what icons normally use is drawn: pictures with their first texture and
 * no text or window frames. The files come from outside, so everything in them
 * is checked.
 *
 * Layouts: WiiBrew "Opening.bnr", "U8 archive", "TPL", "LZ77"; the wiki pages
 * on BRLYT and BRLAN of the Wii modding community.
 *
 * @defgroup wii_channel_icon Channel pictures
 * @{
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Size of the picture. */
#define WII_CHANNEL_ICON_WIDTH 170u
#define WII_CHANNEL_ICON_HEIGHT 96u
/** @brief Bytes of the picture, as RGBA. */
#define WII_CHANNEL_ICON_BYTES (WII_CHANNEL_ICON_WIDTH * WII_CHANNEL_ICON_HEIGHT * 4u)

/**
 * @brief Draw a channel's picture.
 *
 * @param content  The channel's content with index 0.
 * @param size     Its size.
 * @param rgba     The picture, opaque; unchanged on failure.
 *
 * @return false if there is no icon that can be drawn, or no memory.
 */
bool
wii_channel_icon_draw(const uint8_t *content, size_t size, uint8_t rgba[WII_CHANNEL_ICON_BYTES]);

#ifdef __cplusplus
}
#endif

/** @} */
