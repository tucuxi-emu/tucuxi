/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file fpu_estimate.c
 * @brief Table-based fres/frsqrte estimates (see wii/fpu_estimate.h).
 *
 * The tables are the ones Dolphin's hardware-verified interpreter uses:
 * 32 segments each, with a base mantissa and a per-step decrement (or
 * increment) that interpolates inside the segment. Only the top 15 mantissa
 * bits select the entry; the result keeps at most 23 mantissa bits, which is
 * why the estimate is exactly representable in single precision.
 *
 * Derived from Dolphin Emulator Project's Common/FloatUtils.cpp,
 * Copyright 2018 Dolphin Emulator Project, GPL-2.0-or-later.
 */

#include "wii/fpu_estimate.h"

#include <float.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#define DOUBLE_SIGN 0x8000000000000000ULL
#define DOUBLE_EXP 0x7FF0000000000000ULL
#define DOUBLE_FRAC 0x000FFFFFFFFFFFFFULL
#define DOUBLE_QBIT 0x0008000000000000ULL

typedef struct estimate_entry
{
   int64_t base; /**< Mantissa base of the segment, in estimate units. */
   int64_t dec;  /**< Change per table step inside the segment. */
} estimate_entry;

/* Reciprocal square root, 32 segments of 2048 steps. */
static const estimate_entry s_rsqrt_table[32] = {
   {0x1a7e800, -0x568}, {0x17cb800, -0x4f3}, {0x1552800, -0x48d},
   {0x130c000, -0x435}, {0x10f2000, -0x3e7}, {0x0eff000, -0x3a2},
   {0x0d2e000, -0x365}, {0x0b7c000, -0x32e}, {0x09e5000, -0x2fc},
   {0x0867000, -0x2d0}, {0x06ff000, -0x2a8}, {0x05ab800, -0x283},
   {0x046a000, -0x261}, {0x0339800, -0x243}, {0x0218800, -0x226},
   {0x0105800, -0x20b}, {0x3ffa000, -0x7a4}, {0x3c29000, -0x700},
   {0x38aa000, -0x670}, {0x3572000, -0x5f2}, {0x3279000, -0x584},
   {0x2fb7000, -0x524}, {0x2d26000, -0x4cc}, {0x2ac0000, -0x47e},
   {0x2881000, -0x43a}, {0x2665000, -0x3fa}, {0x2468000, -0x3c2},
   {0x2287000, -0x38e}, {0x20c1000, -0x35e}, {0x1f12000, -0x332},
   {0x1d79000, -0x30a}, {0x1bf4000, -0x2e6},
};

/* Reciprocal, 32 segments of 1024 steps. */
static const estimate_entry s_recip_table[32] = {
   {0x7ff800, 0x3e1}, {0x783800, 0x3a7}, {0x70ea00, 0x371},
   {0x6a0800, 0x340}, {0x638800, 0x313}, {0x5d6200, 0x2ea},
   {0x579000, 0x2c4}, {0x520800, 0x2a0}, {0x4cc800, 0x27f},
   {0x47ca00, 0x261}, {0x430800, 0x245}, {0x3e8000, 0x22a},
   {0x3a2c00, 0x212}, {0x360800, 0x1fb}, {0x321400, 0x1e5},
   {0x2e4a00, 0x1d1}, {0x2aa800, 0x1be}, {0x272c00, 0x1ac},
   {0x23d600, 0x19b}, {0x209e00, 0x18b}, {0x1d8800, 0x17c},
   {0x1a9000, 0x16e}, {0x17ae00, 0x15b}, {0x14f800, 0x15b},
   {0x124400, 0x143}, {0x0fbe00, 0x143}, {0x0d3800, 0x12d},
   {0x0ade00, 0x12d}, {0x088400, 0x11a}, {0x065000, 0x11a},
   {0x041c00, 0x108}, {0x020c00, 0x106},
};

static double
from_bits(uint64_t bits)
{
   double value = 0.0;
   memcpy(&value, &bits, sizeof(value));
   return value;
}

static uint64_t
to_bits(double value)
{
   uint64_t bits = 0;
   memcpy(&bits, &value, sizeof(bits));
   return bits;
}

/* Set the quiet bit, as hardware does when a signalling NaN is consumed. */
static double
make_quiet(double value)
{
   return from_bits(to_bits(value) | DOUBLE_QBIT);
}

double
wii_fpu_reciprocal_estimate(double value)
{
   int64_t integral = (int64_t) to_bits(value);
   const int64_t mantissa = integral & (int64_t) DOUBLE_FRAC;
   const int64_t sign = integral & (int64_t) DOUBLE_SIGN;
   int64_t exponent = integral & (int64_t) DOUBLE_EXP;

   /* Zero estimates to an infinity with the input's sign. */
   if (mantissa == 0 && exponent == 0) {
      return from_bits((uint64_t) sign | DOUBLE_EXP);
   }

   /* Infinity estimates to a signed zero, NaNs are quieted. */
   if (exponent == (int64_t) DOUBLE_EXP) {
      if (mantissa == 0) {
         return from_bits((uint64_t) sign);
      }
      return make_quiet(value);
   }

   /* Inputs below 2^-128 or at least 2^126 have no representable estimate. */
   if (exponent < (895LL << 52)) {
      return copysign((double) FLT_MAX, value);
   }
   if (exponent >= (1149LL << 52)) {
      return copysign(0.0, value);
   }

   exponent = (0x7FDLL << 52) - exponent;
   const int64_t i = mantissa >> 37;
   const estimate_entry *entry = &s_recip_table[i / 1024];
   integral = sign | exponent;
   integral |= (entry->base - (entry->dec * (i % 1024) + 1) / 2) << 29;
   return from_bits((uint64_t) integral);
}

double
wii_fpu_rsqrt_estimate(double value)
{
   int64_t integral = (int64_t) to_bits(value);
   int64_t mantissa = integral & (int64_t) DOUBLE_FRAC;
   const int64_t sign = integral & (int64_t) DOUBLE_SIGN;
   int64_t exponent = integral & (int64_t) DOUBLE_EXP;

   /* Zero estimates to an infinity with the input's sign. */
   if (mantissa == 0 && exponent == 0) {
      return from_bits((uint64_t) sign | DOUBLE_EXP);
   }

   /* Infinity estimates to zero; negative infinity is not a valid input. */
   if (exponent == (int64_t) DOUBLE_EXP) {
      if (mantissa == 0) {
         return sign ? NAN : 0.0;
      }
      return make_quiet(value);
   }

   /* Negative inputs are invalid and produce a quiet NaN. */
   if (sign) {
      return NAN;
   }

   /* Normalise denormal inputs: shift until the implicit bit appears. */
   if (exponent == 0) {
      do {
         exponent -= 1LL << 52;
         mantissa <<= 1;
      } while ((mantissa & (1LL << 52)) == 0);
      mantissa &= (1LL << 52) - 1;
      exponent += 1LL << 52;
   }

   const int64_t exponent_lsb = exponent & (1LL << 52);
   exponent = ((0x3FFLL << 52) - ((exponent - (0x3FELL << 52)) / 2)) &
              (int64_t) DOUBLE_EXP;
   integral = sign | exponent;

   const int64_t i = (exponent_lsb | mantissa) >> 37;
   const estimate_entry *entry = &s_rsqrt_table[i / 2048];
   integral |= (entry->base + entry->dec * (i % 2048)) << 26;
   return from_bits((uint64_t) integral);
}
