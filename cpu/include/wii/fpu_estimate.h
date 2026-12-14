/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Broadway's table-based reciprocal and reciprocal-square-root
 *        estimates: fres, frsqrte, ps_res and ps_rsqrte.
 *
 * The PowerPC architecture defines fres and frsqrte as estimates with about
 * 12 bits of accuracy, computed from a table indexed by the leading mantissa
 * bits plus a linear interpolation inside each table segment. The tables
 * and the interpolation below follow Dolphin's hardware-verified
 * implementation (`Common/FloatUtils.cpp`), so the results match Broadway
 * bit for bit, including the zero low mantissa bits.
 *
 * Special cases follow the architecture rather than host libm: an estimate
 * of zero is an infinity with the input's sign, an estimate of infinity is a
 * signed zero, negative square-root inputs produce a quiet NaN, and signalling
 * NaNs are quieted. The caller owns FPSCR exception bits.
 */

#pragma once

/**
 * Estimate 1 / @p value as fres or ps_res do.
 *
 * @param value Input, normally a value widened from single precision.
 * @return 1 / @p value to about 12 bits, exactly as Broadway encodes it.
 */
double
wii_fpu_reciprocal_estimate(double value);

/**
 * Estimate 1 / sqrt(@p value) as frsqrte or ps_rsqrte do.
 *
 * @param value Input, normally a value widened from single precision.
 * @return The estimate exactly as Broadway encodes it.
 */
double
wii_fpu_rsqrt_estimate(double value);
