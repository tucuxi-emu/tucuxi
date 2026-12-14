/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief GX2 enums the host build needs, without wut.
 *
 * Only the enumerators gxToGx2's host-testable code uses are here, with
 * GX2's values. They are part of the binary interface wut implements, so a
 * mismatch would fail to link or show up as wrong rasterizer state; the cull
 * tests check the values they rely on. The Wii U build uses wut's real
 * header, which comes first on its include path.
 */

#pragma once

/** Front face for GX2SetCullOnlyControl(); wut's GX2FrontFace. */
typedef enum GX2FrontFace
{
   GX2_FRONT_FACE_CCW = 0,
   GX2_FRONT_FACE_CW = 1
} GX2FrontFace;
