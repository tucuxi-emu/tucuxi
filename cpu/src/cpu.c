/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/cpu.h"

#include <float.h>
#include <math.h>
#include <string.h>

#include "wii/fpu_estimate.h"

#define SPR_LR  8u
#define SPR_CTR 9u

/* PowerPC exception vectors begin at 0x80000000; the first entry (reset)
 * starts at offset 0x100. */
#define WII_VECTOR_BASE 0x80000000u

#define VECTOR_DSI         0x300u
#define VECTOR_ISI         0x400u
#define VECTOR_EXTERNAL    0x500u
#define VECTOR_ALIGNMENT   0x600u
#define VECTOR_PROGRAM     0x700u
/* SRR1[14]: the program exception is a trap. */
#define SRR1_TRAP          0x00020000u
#define VECTOR_FP          0x800u
#define VECTOR_DECREMENTER 0x900u
#define VECTOR_SYSCALL     0xC00u

#define SPR_DSISR 18u
#define SPR_DAR   19u
#define SPR_DEC   22u
#define SPR_SRR0  26u
#define SPR_SRR1  27u
#define SPR_TBL   268u
#define SPR_TBU   269u
#define SPR_TBL_WRITE 284u
#define SPR_TBU_WRITE 285u
#define SPR_PVR   287u

/* FPSCR exception and status bits, in PowerPC bit-number order. */
#define FPSCR_FX     0x80000000u
#define FPSCR_FEX    0x40000000u
#define FPSCR_VX     0x20000000u
#define FPSCR_OX     0x10000000u
#define FPSCR_UX     0x08000000u
#define FPSCR_ZX     0x04000000u
#define FPSCR_XX     0x02000000u
#define FPSCR_VXSNAN 0x01000000u
#define FPSCR_VXISI  0x00800000u
#define FPSCR_VXIDI  0x00400000u
#define FPSCR_VXZDZ  0x00200000u
#define FPSCR_VXIMZ  0x00100000u
#define FPSCR_VXVC   0x00080000u
/* Bits 21-23, below FR, FI and FPRF. */
#define FPSCR_VXSOFT 0x00000400u
#define FPSCR_VXSQRT 0x00000200u
#define FPSCR_VXCVI  0x00000100u
#define FPSCR_VX_MASK (FPSCR_VXSNAN | FPSCR_VXISI | FPSCR_VXIDI | \
                       FPSCR_VXZDZ | FPSCR_VXIMZ | FPSCR_VXVC | \
                       FPSCR_VXSOFT | FPSCR_VXSQRT | FPSCR_VXCVI)
#define FPSCR_FPRF_MASK 0x0001F000u
#define FPSCR_FPCC_MASK 0x0000F000u
/* Exception enable bits. */
#define FPSCR_VE 0x00000080u
#define FPSCR_OE 0x00000040u
#define FPSCR_UE 0x00000020u
#define FPSCR_ZE 0x00000010u
#define FPSCR_XE 0x00000008u

static uint32_t
sign_extend16(uint32_t value)
{
   return (uint32_t) (int32_t) (int16_t) (value & 0xFFFFu);
}

static uint32_t
sign_extend26(uint32_t value)
{
   value &= 0x03FFFFFCu;
   if (value & 0x02000000u) {
      value |= 0xFC000000u;
   }
   return value;
}

static uint32_t
rotate_left(uint32_t value, unsigned count)
{
   count &= 31u;
   if (count == 0) {
      return value;
   }
   return (value << count) | (value >> (32u - count));
}

/* Bits are numbered 0 (MSB) to 31 (LSB), as in the PowerPC manuals. */
static uint32_t
mask_mb_me(unsigned mb, unsigned me)
{
   uint32_t mask = 0;

   for (unsigned bit = 0; bit < 32; bit++) {
      const bool selected = (mb <= me) ? (bit >= mb && bit <= me)
                                       : (bit >= mb || bit <= me);
      if (selected) {
         mask |= 1u << (31u - bit);
      }
   }
   return mask;
}

static int
cr_get(const wii_cpu *cpu, unsigned bit)
{
   return (int) ((cpu->cr >> (31u - bit)) & 1u);
}

static void
cr_set_bit(wii_cpu *cpu, unsigned bit, bool value)
{
   const uint32_t mask = 1u << (31u - bit);
   if (value) {
      cpu->cr |= mask;
   } else {
      cpu->cr &= ~mask;
   }
}

static void
cr_set_field(wii_cpu *cpu, unsigned field, uint32_t value)
{
   const unsigned shift = 28u - field * 4u;
   const uint32_t mask = 0xFu << shift;
   cpu->cr = (cpu->cr & ~mask) | ((value & 0xFu) << shift);
}

static uint32_t
byte_swap32(uint32_t value)
{
   return (value >> 24) | ((value >> 8) & 0xFF00u) | ((value << 8) & 0xFF0000u) |
          (value << 24);
}

static void
cr_set0(wii_cpu *cpu, uint32_t result)
{
   const int32_t signed_result = (int32_t) result;
   const uint32_t so = (cpu->xer >> 31) & 1u;
   const uint32_t value = ((signed_result < 0) ? 8u : 0u) |
                          ((signed_result > 0) ? 4u : 0u) |
                          ((signed_result == 0) ? 2u : 0u) | so;
   cr_set_field(cpu, 0, value);
}

static void
set_xer_ca(wii_cpu *cpu, bool carry)
{
   const uint32_t mask = 1u << 29;
   if (carry) {
      cpu->xer |= mask;
   } else {
      cpu->xer &= ~mask;
   }
}

static uint32_t
fpu_result_class(double value)
{
   if (isnan(value)) {
      return 0x11u; /* QNaN; signaling NaNs are folded into this class. */
   }
   if (isinf(value)) {
      return signbit(value) ? 0x09u : 0x05u;
   }
   if (value == 0.0) {
      return signbit(value) ? 0x12u : 0x02u;
   }
   if (fabs(value) < DBL_MIN) {
      return signbit(value) ? 0x18u : 0x14u;
   }
   return signbit(value) ? 0x08u : 0x04u;
}

static void
fpu_update_summary(wii_cpu *cpu)
{
   if ((cpu->fpscr & FPSCR_VX_MASK) != 0) {
      cpu->fpscr |= FPSCR_VX;
   } else {
      cpu->fpscr &= ~FPSCR_VX;
   }

   /* FEX reports an enabled exception: the summary of the status bits whose
    * enable bit is set, not simply any status at all. */
   uint32_t enabled = 0;
   if ((cpu->fpscr & FPSCR_VE) != 0) {
      enabled |= cpu->fpscr & FPSCR_VX;
   }
   if ((cpu->fpscr & FPSCR_OE) != 0) {
      enabled |= cpu->fpscr & FPSCR_OX;
   }
   if ((cpu->fpscr & FPSCR_UE) != 0) {
      enabled |= cpu->fpscr & FPSCR_UX;
   }
   if ((cpu->fpscr & FPSCR_ZE) != 0) {
      enabled |= cpu->fpscr & FPSCR_ZX;
   }
   if ((cpu->fpscr & FPSCR_XE) != 0) {
      enabled |= cpu->fpscr & FPSCR_XX;
   }
   if (enabled != 0) {
      cpu->fpscr |= FPSCR_FEX;
   } else {
      cpu->fpscr &= ~FPSCR_FEX;
   }
}

/* True for a signalling NaN: exponent all ones, a non-zero fraction, and the
 * quiet bit clear. */
static bool
fpu_is_snan(double value)
{
   uint64_t bits = 0;
   memcpy(&bits, &value, sizeof(bits));
   return (bits & 0x7FF0000000000000ull) == 0x7FF0000000000000ull &&
          (bits & 0x000FFFFFFFFFFFFFull) != 0 &&
          (bits & 0x0008000000000000ull) == 0;
}

/* A signalling NaN operand raises VXSNAN; a quiet NaN does not. */
static void
fpu_flag_snan(wii_cpu *cpu, double value)
{
   if (fpu_is_snan(value)) {
      cpu->fpscr |= FPSCR_VXSNAN;
   }
}

static void
fpu_note_single_rounding(wii_cpu *cpu, double exact, double rounded)
{
   if (!isfinite(exact)) {
      return;
   }
   const bool inexact = rounded != exact;
   if (isinf(rounded)) {
      /* Rounding a finite result past the largest single is an overflow; it
       * is always inexact. */
      cpu->fpscr |= FPSCR_OX | FPSCR_XX;
   } else if (rounded != 0.0 && fabs(rounded) < FLT_MIN) {
      /* A subnormal result that lost bits is a tiny inexact result. */
      if (inexact) {
         cpu->fpscr |= FPSCR_UX | FPSCR_XX;
      }
   } else if (rounded == 0.0 && exact != 0.0 && fabs(exact) < FLT_MIN) {
      cpu->fpscr |= FPSCR_UX | FPSCR_XX;
   } else if (inexact) {
      cpu->fpscr |= FPSCR_XX;
   }
}

/* Exact rounding error of a + b, computed without extended precision
 * (Knuth's TwoSum). Valid while the sum and both operands are finite. */
static double
fpu_two_sum_error(double a, double b, double sum)
{
   const double bb = sum - a;
   return (a - (sum - bb)) + (b - bb);
}

/* Exact rounding error of a * b (Dekker's two-product). Valid for normal
 * operands whose split does not overflow; callers guard the range. */
static double
fpu_two_product_error(double a, double b, double product)
{
   const double split = 134217729.0; /* 2^27 + 1 */
   const double at = a * split;
   const double ah = at - (at - a);
   const double al = a - ah;
   const double bt = b * split;
   const double bh = bt - (bt - b);
   const double bl = b - bh;
   return ((ah * bh - product) + ah * bl + al * bh) + al * bl;
}

/* Record a double-precision result that lost bits, and the underflow that a
 * tiny result implies. */
static void
fpu_note_double_rounding(wii_cpu *cpu, double result, bool inexact)
{
   if (!inexact) {
      return;
   }
   cpu->fpscr |= FPSCR_XX;
   if (result != 0.0 && fabs(result) < DBL_MIN) {
      cpu->fpscr |= FPSCR_UX;
   }
}

/* Inexact status for a fused double operation, from the exact product and
 * sum errors. The caller guards the operand range that the split needs. */
static void
fpu_note_double_fused(wii_cpu *cpu, double a, double c, double b, double result,
                      bool subtract)
{
   if (!isfinite(result) || !isfinite(a) || !isfinite(b) || !isfinite(c) ||
       fabs(a) >= 1e300 || fabs(c) >= 1e300) {
      return;
   }
   const double product = a * c;
   const double product_error = fpu_two_product_error(a, c, product);
   const double addend = subtract ? -b : b;
   const double sum = product + addend;
   const double sum_error = fpu_two_sum_error(product, addend, sum);
   fpu_note_double_rounding(cpu, result, (sum_error + product_error) != 0.0);
}

static void
fpu_set_result(wii_cpu *cpu, unsigned frd, double value, bool single)
{
   if (single) {
      const double rounded = (double) (float) value;
      fpu_note_single_rounding(cpu, value, rounded);
      value = rounded;
   }
   cpu->fpscr = (cpu->fpscr & ~FPSCR_FPRF_MASK) |
                (fpu_result_class(value) << 12);
   cpu->fpr[frd] = value;
   fpu_update_summary(cpu);
}

static void
fpu_set_integer_result(wii_cpu *cpu, unsigned frd, int32_t value)
{
   /* fctiw/fctiwz define only the low word. Keep a deterministic sign-extended
    * value so integer consumers and debugging see stable bits. */
   const uint64_t raw = (uint64_t) (int64_t) value;
   memcpy(&cpu->fpr[frd], &raw, sizeof(raw));
   cpu->fpscr = (cpu->fpscr & ~FPSCR_FPRF_MASK) |
                (fpu_result_class((double) value) << 12);
   fpu_update_summary(cpu);
}

static int32_t
fpu_round_to_i32(wii_cpu *cpu, double value, bool truncate)
{
   if (isnan(value)) {
      /* QNaN and SNaN both raise VXCVI; only a signalling NaN raises
       * VXSNAN. */
      fpu_flag_snan(cpu, value);
      cpu->fpscr |= FPSCR_VXCVI;
      return 0;
   }
   if (value > 2147483647.0) {
      cpu->fpscr |= FPSCR_VXCVI;
      return INT32_MAX;
   }
   if (value < -2147483648.0) {
      cpu->fpscr |= FPSCR_VXCVI;
      return INT32_MIN;
   }

   int32_t result = (int32_t) value; /* truncation toward zero */
   if (truncate) {
      return result;
   }

   const double fraction = value - (double) result;
   const unsigned rounding = (cpu->fpscr >> 10) & 3u;
   if (rounding == 0) { /* round to nearest, ties to even */
      if (fraction > 0.5 ||
          (fraction == 0.5 && (result & 1) != 0)) {
         result++;
      } else if (fraction < -0.5 ||
                 (fraction == -0.5 && (result & 1) != 0)) {
         result--;
      }
   } else if (rounding == 2 && fraction > 0.0) {
      result++;
   } else if (rounding == 3 && fraction < 0.0) {
      result--;
   }
   return result;
}

static uint32_t
effective_address(const wii_cpu *cpu, unsigned ra, uint32_t displacement)
{
   return (ra ? cpu->gpr[ra] : 0u) + displacement;
}

static uint32_t
arithmetic_shift_right(wii_cpu *cpu, uint32_t value, unsigned shift)
{
   const bool negative = (value & 0x80000000u) != 0;
   uint32_t result;
   bool discarded_one;

   if (shift >= 32) {
      result = negative ? UINT32_MAX : 0u;
      discarded_one = negative;
   } else {
      result = value >> shift;
      if (negative && shift != 0) {
         result |= UINT32_MAX << (32u - shift);
      }
      discarded_one = negative && (value & ((1u << shift) - 1u)) != 0;
   }

   set_xer_ca(cpu, discarded_one);
   return result;
}

static void
enter_exception(wii_cpu *cpu, uint32_t vector, uint32_t srr0, uint32_t srr1)
{
   if (cpu->exception_count == 0) {
      cpu->first_exception_pc = srr0;
      cpu->first_exception_vector = vector;
   }
   cpu->exception_count++;
   cpu->srr0 = srr0;
   cpu->srr1 = srr1;
   /* Floating point goes off too: a handler that uses it, or a thread it
    * switches to, first gets its registers loaded (VECTOR_FP). */
   cpu->msr &= ~(WII_MSR_EE | WII_MSR_PR | WII_MSR_FP | WII_MSR_FE0 | WII_MSR_FE1 |
                 WII_MSR_RI);
   cpu->pc = WII_VECTOR_BASE + vector;
}

/* Take the floating-point enabled-exception program interrupt when the
 * instruction raised a status bit whose enable is set and MSR enables
 * floating-point exceptions. A pending exception does not re-interrupt every
 * instruction; it interrupts when it is generated, as Dolphin does.
 *
 * @return true if an exception was taken, in which case the caller must not
 *         advance the PC.
 */
static bool
fpu_check_enabled_exception(wii_cpu *cpu, uint32_t fpscr_before)
{
   const uint32_t raised = cpu->fpscr & ~fpscr_before;
   const bool enabled =
      ((raised & FPSCR_VX_MASK) != 0 && (cpu->fpscr & FPSCR_VE) != 0) ||
      ((raised & FPSCR_OX) != 0 && (cpu->fpscr & FPSCR_OE) != 0) ||
      ((raised & FPSCR_UX) != 0 && (cpu->fpscr & FPSCR_UE) != 0) ||
      ((raised & FPSCR_ZX) != 0 && (cpu->fpscr & FPSCR_ZE) != 0) ||
      ((raised & FPSCR_XX) != 0 && (cpu->fpscr & FPSCR_XE) != 0);
   if (!enabled || (cpu->msr & (WII_MSR_FE0 | WII_MSR_FE1)) == 0) {
      return false;
   }

   if (cpu->guest_mode) {
      enter_exception(cpu, VECTOR_PROGRAM, cpu->pc, cpu->msr);
   } else {
      cpu->halt = WII_HALT_TRAP;
   }
   return true;
}

static void
raise_dsi(wii_cpu *cpu, uint32_t address, bool store, uint32_t pc)
{
   cpu->dar = address;
   cpu->dsisr = WII_DSISR_NOT_FOUND | (store ? WII_DSISR_STORE : 0u);
   enter_exception(cpu, VECTOR_DSI, pc, cpu->msr);
}

static bool
cpu_mem_read(wii_cpu *cpu, uint32_t address, unsigned size, uint32_t *value)
{
   if (wii_mem_read(cpu->memory, address, size, value)) {
      return true;
   }

   if (cpu->guest_mode) {
      raise_dsi(cpu, address, false, cpu->pc);
      return false;
   }

   cpu->halt = WII_HALT_MEMORY_FAULT;
   return false;
}

static bool
cpu_mem_write(wii_cpu *cpu, uint32_t address, unsigned size, uint32_t value)
{
   if (wii_mem_write(cpu->memory, address, size, value)) {
      return true;
   }

   if (cpu->guest_mode) {
      raise_dsi(cpu, address, true, cpu->pc);
      return false;
   }

   cpu->halt = WII_HALT_MEMORY_FAULT;
   return false;
}

static bool
cpu_mem_read64(wii_cpu *cpu, uint32_t address, uint64_t *value)
{
   uint32_t high;
   uint32_t low;
   if (!cpu_mem_read(cpu, address, 4, &high) ||
       !cpu_mem_read(cpu, address + 4u, 4, &low)) {
      return false;
   }
   *value = ((uint64_t) high << 32) | low;
   return true;
}

static bool
cpu_mem_write64(wii_cpu *cpu, uint32_t address, uint64_t value)
{
   return cpu_mem_write(cpu, address, 4, (uint32_t) (value >> 32)) &&
          cpu_mem_write(cpu, address + 4u, 4, (uint32_t) value);
}

/* Load or store `count` bytes between memory and consecutive GPRs, starting
 * at `reg`; each register is filled or read most significant byte first. */
static bool
cpu_move_string(wii_cpu *cpu, uint32_t address, unsigned reg, unsigned count, bool loading)
{
   unsigned remaining = count;

   for (unsigned offset = 0; remaining > 0; offset += 4) {
      const unsigned bytes = (remaining < 4) ? remaining : 4;
      uint32_t value = loading ? 0 : cpu->gpr[reg];

      for (unsigned b = 0; b < bytes; b++) {
         uint32_t byte = (value >> (8 * (3 - b))) & 0xFFu;
         if (loading) {
            if (!cpu_mem_read(cpu, address + offset + b, 1, &byte)) {
               return false;
            }
            value = (value & ~(0xFFu << (8 * (3 - b)))) | ((byte & 0xFFu) << (8 * (3 - b)));
         } else {
            if (!cpu_mem_write(cpu, address + offset + b, 1, byte)) {
               return false;
            }
         }
      }

      if (loading) {
         cpu->gpr[reg] = value;
      }
      remaining -= bytes;
      reg = (reg + 1) & 0x1F;
   }
   return true;
}

/* GQR quantization types (Broadway user manual, GQR LD_TYPE/ST_TYPE). */
enum
{
   QUANT_FLOAT = 0,
   QUANT_U8 = 4,
   QUANT_U16 = 5,
   QUANT_S8 = 6,
   QUANT_S16 = 7,
};

/* Size in bytes of one quantized element; reserved types 1-3 act as float. */
static unsigned
quant_size(unsigned type)
{
   switch (type) {
   case QUANT_U8:
   case QUANT_S8:
      return 1;
   case QUANT_U16:
   case QUANT_S16:
      return 2;
   default:
      return 4;
   }
}

/* The 6-bit signed scale field of a GQR half. */
static int
quant_scale(uint32_t field)
{
   return (field & 0x20u) ? (int) (field & 0x3Fu) - 64 : (int) (field & 0x3Fu);
}

/* 2^-32 to 2^32. Every scale of a GQR is one of these, and multiplying by it
 * gives what ldexp() does for the cost of one instruction. */
static const double k_quant_scale[65] = {
   0x1p-32, 0x1p-31, 0x1p-30, 0x1p-29, 0x1p-28, 0x1p-27, 0x1p-26, 0x1p-25,
   0x1p-24, 0x1p-23, 0x1p-22, 0x1p-21, 0x1p-20, 0x1p-19, 0x1p-18, 0x1p-17,
   0x1p-16, 0x1p-15, 0x1p-14, 0x1p-13, 0x1p-12, 0x1p-11, 0x1p-10, 0x1p-9,
   0x1p-8, 0x1p-7, 0x1p-6, 0x1p-5, 0x1p-4, 0x1p-3, 0x1p-2, 0x1p-1,
   0x1p0, 0x1p1, 0x1p2, 0x1p3, 0x1p4, 0x1p5, 0x1p6, 0x1p7,
   0x1p8, 0x1p9, 0x1p10, 0x1p11, 0x1p12, 0x1p13, 0x1p14, 0x1p15,
   0x1p16, 0x1p17, 0x1p18, 0x1p19, 0x1p20, 0x1p21, 0x1p22, 0x1p23,
   0x1p24, 0x1p25, 0x1p26, 0x1p27, 0x1p28, 0x1p29, 0x1p30, 0x1p31,
   0x1p32,
};

static double
quant_load_value(uint32_t raw, unsigned type, double scale)
{
   switch (type) {
   case QUANT_U8:
      return (double) (uint8_t) raw * scale;
   case QUANT_U16:
      return (double) (uint16_t) raw * scale;
   case QUANT_S8:
      return (double) (int8_t) raw * scale;
   case QUANT_S16:
      return (double) (int16_t) raw * scale;
   default: {
      float value;
      memcpy(&value, &raw, sizeof(value));
      return (double) value;
   }
   }
}

static uint32_t
quant_store_value(double value, unsigned type, double scale)
{
   double lo;
   double hi;

   switch (type) {
   case QUANT_U8:
      lo = 0.0;
      hi = 255.0;
      break;
   case QUANT_U16:
      lo = 0.0;
      hi = 65535.0;
      break;
   case QUANT_S8:
      lo = -128.0;
      hi = 127.0;
      break;
   case QUANT_S16:
      lo = -32768.0;
      hi = 32767.0;
      break;
   default: {
      const float single = (float) value;
      uint32_t raw;
      memcpy(&raw, &single, sizeof(raw));
      return raw;
   }
   }

   /* Integer stores scale, saturate to the type's range and truncate. */
   double scaled = value * scale;
   if (isnan(scaled)) {
      scaled = 0.0;
   }
   scaled = scaled < lo ? lo : (scaled > hi ? hi : scaled);
   return (uint32_t) (int32_t) scaled;
}

/* psq_l / psq_lu: load one or two quantized elements into ps0/ps1 of frd. */
static bool
cpu_psq_load(wii_cpu *cpu, uint32_t address, unsigned frd, unsigned gqr, bool one)
{
   const uint32_t q = cpu->spr_high[gqr];
   const unsigned type = (q >> 16) & 7u;
   const double scale = k_quant_scale[32 - quant_scale(q >> 24)];
   const unsigned size = quant_size(type);
   uint32_t raw0 = 0;
   uint32_t raw1 = 0;

   if (!cpu_mem_read(cpu, address, size, &raw0) ||
       (!one && !cpu_mem_read(cpu, address + size, size, &raw1))) {
      return false;
   }
   cpu->fpr[frd] = quant_load_value(raw0, type, scale);
   cpu->ps1[frd] = one ? 1.0 : quant_load_value(raw1, type, scale);
   return true;
}

/* psq_st / psq_stu: store ps0 (and ps1 unless `one`) of frs, quantized. */
static bool
cpu_psq_store(wii_cpu *cpu, uint32_t address, unsigned frs, unsigned gqr, bool one)
{
   const uint32_t q = cpu->spr_high[gqr];
   const unsigned type = q & 7u;
   const double scale = k_quant_scale[32 + quant_scale(q >> 8)];
   const unsigned size = quant_size(type);

   return cpu_mem_write(cpu, address, size,
                        quant_store_value(cpu->fpr[frs], type, scale)) &&
          (one || cpu_mem_write(cpu, address + size, size,
                                quant_store_value(cpu->ps1[frs], type, scale)));
}

bool
wii_cpu_quantized(wii_cpu *cpu, uint32_t instruction)
{
   const unsigned opcode = instruction >> 26;
   const unsigned fr = (instruction >> 21) & 0x1Fu;
   const unsigned ra = (instruction >> 16) & 0x1Fu;
   uint32_t offset;
   unsigned gqr;
   bool store;
   bool update;
   bool one;

   if (opcode == 56 || opcode == 57 || opcode == 60 || opcode == 61) {
      offset = (instruction & 0x800u) ? (instruction | 0xFFFFF000u)
                                      : (instruction & 0xFFFu);
      gqr = (instruction >> 12) & 7u;
      one = ((instruction >> 15) & 1u) != 0;
      store = opcode >= 60;
      update = (opcode & 1u) != 0;
   } else {
      const unsigned xo = (instruction >> 1) & 0x3Fu;
      if (opcode != 4 || (xo & ~33u) != 6u || (instruction & 1u) != 0) {
         return false;
      }
      offset = cpu->gpr[(instruction >> 11) & 0x1Fu];
      gqr = (instruction >> 7) & 7u;
      one = ((instruction >> 10) & 1u) != 0;
      store = (xo & 1u) != 0;
      update = xo >= 38;
   }
   if (cpu->halt != WII_HALT_NONE || (cpu->msr & WII_MSR_FP) == 0) {
      return false;
   }

   const uint32_t address = (update || ra ? cpu->gpr[ra] : 0u) + offset;
   const uint32_t q = cpu->spr_high[gqr] >> (store ? 0 : 16);
   const unsigned type = q & 7u;
   const unsigned size = quant_size(type);
   const int shift = quant_scale(q >> 8);
   uint8_t *host = wii_mem_ram_or_cache(cpu->memory, address,
                                        one ? size : 2u * size);
   if (!host) {
      return false;
   }
   if (store) {
      const double scale = k_quant_scale[32 + shift];
      wii_mem_store_be(host, size, quant_store_value(cpu->fpr[fr], type, scale));
      if (!one) {
         wii_mem_store_be(host + size, size,
                          quant_store_value(cpu->ps1[fr], type, scale));
      }
   } else {
      const double scale = k_quant_scale[32 - shift];
      cpu->fpr[fr] = quant_load_value(wii_mem_load_be(host, size), type, scale);
      cpu->ps1[fr] = one ? 1.0
                         : quant_load_value(wii_mem_load_be(host + size, size),
                                            type, scale);
   }
   if (update) {
      cpu->gpr[ra] = address;
   }
   cpu->last_instruction = instruction;
   cpu->pc += 4u;
   return true;
}

static float
cpu_ps0(const wii_cpu *cpu, unsigned reg)
{
   return (float) cpu->fpr[reg];
}

static float
cpu_ps1(const wii_cpu *cpu, unsigned reg)
{
   return (float) cpu->ps1[reg];
}

static void
cpu_ps_store(wii_cpu *cpu, unsigned reg, float ps0, float ps1)
{
   cpu->fpr[reg] = ps0;
   cpu->ps1[reg] = ps1;
   cpu->fpscr = (cpu->fpscr & ~FPSCR_FPRF_MASK) |
                (fpu_result_class(ps0) << 12);
   fpu_update_summary(cpu);
}

/* A paired-single move, merge or select: unlike arithmetic it leaves the
 * FPSCR, FPRF included, as it was. */
static void
cpu_ps_move(wii_cpu *cpu, unsigned reg, float ps0, float ps1)
{
   cpu->fpr[reg] = ps0;
   cpu->ps1[reg] = ps1;
}

/* Store two lanes computed from double intermediates: round each lane to
 * single precision, record the rounding status, and update FPRF from ps0. */
static void
cpu_ps_store_rounded(wii_cpu *cpu, unsigned reg, double ps0, double ps1)
{
   const double rounded0 = (double) (float) ps0;
   const double rounded1 = (double) (float) ps1;
   fpu_note_single_rounding(cpu, ps0, rounded0);
   fpu_note_single_rounding(cpu, ps1, rounded1);
   cpu->fpr[reg] = (float) rounded0;
   cpu->ps1[reg] = (float) rounded1;
   cpu->fpscr = (cpu->fpscr & ~FPSCR_FPRF_MASK) |
                (fpu_result_class((float) rounded0) << 12);
   fpu_update_summary(cpu);
}

/* FPSCR invalid-operation status for one paired-single add or subtraction. */
static void
fpu_ps_flag_add(wii_cpu *cpu, double a0, double b0, double r0,
                double a1, double b1, double r1)
{
   fpu_flag_snan(cpu, a0);
   fpu_flag_snan(cpu, b0);
   fpu_flag_snan(cpu, a1);
   fpu_flag_snan(cpu, b1);
   if ((isnan(r0) && !isnan(a0) && !isnan(b0)) ||
       (isnan(r1) && !isnan(a1) && !isnan(b1))) {
      cpu->fpscr |= FPSCR_VXISI;
   }
}

/* FPSCR invalid-operation status for one paired-single multiplication. */
static void
fpu_ps_flag_mul(wii_cpu *cpu, double a0, double b0, double r0,
                double a1, double b1, double r1)
{
   fpu_flag_snan(cpu, a0);
   fpu_flag_snan(cpu, b0);
   fpu_flag_snan(cpu, a1);
   fpu_flag_snan(cpu, b1);
   if ((isnan(r0) && !isnan(a0) && !isnan(b0)) ||
       (isnan(r1) && !isnan(a1) && !isnan(b1))) {
      cpu->fpscr |= FPSCR_VXIMZ;
   }
}

/* FPSCR invalid-operation and zero-divide status for one paired-single
 * division. */
static void
fpu_ps_flag_div(wii_cpu *cpu, double a0, double b0, double r0,
                double a1, double b1, double r1)
{
   fpu_flag_snan(cpu, a0);
   fpu_flag_snan(cpu, b0);
   fpu_flag_snan(cpu, a1);
   fpu_flag_snan(cpu, b1);
   for (unsigned lane = 0; lane < 2; lane++) {
      const double a = lane ? a1 : a0;
      const double b = lane ? b1 : b0;
      const double r = lane ? r1 : r0;
      if (isinf(r) && b == 0.0) {
         cpu->fpscr |= FPSCR_ZX;
      } else if (isnan(r)) {
         if (b == 0.0) {
            cpu->fpscr |= FPSCR_VXZDZ;
         } else if (isinf(a) && isinf(b)) {
            cpu->fpscr |= FPSCR_VXIDI;
         }
      }
   }
}

/* FPSCR invalid-operation status for one paired-single fused operation:
 * FRA * FRC +/- FRB, evaluated per lane. */
static void
fpu_ps_flag_fused(wii_cpu *cpu, double a0, double c0, double b0, double r0,
                  double a1, double c1, double b1, double r1)
{
   fpu_flag_snan(cpu, a0);
   fpu_flag_snan(cpu, b0);
   fpu_flag_snan(cpu, c0);
   fpu_flag_snan(cpu, a1);
   fpu_flag_snan(cpu, b1);
   fpu_flag_snan(cpu, c1);
   for (unsigned lane = 0; lane < 2; lane++) {
      const double a = lane ? a1 : a0;
      const double b = lane ? b1 : b0;
      const double c = lane ? c1 : c0;
      const double r = lane ? r1 : r0;
      if (isnan(r)) {
         if (isnan(a * c) && !isnan(a) && !isnan(c)) {
            cpu->fpscr |= FPSCR_VXIMZ;
         } else if (!isnan(a) && !isnan(b) && !isnan(c)) {
            cpu->fpscr |= FPSCR_VXISI;
         }
      }
   }
}

static void
cpu_ps_compare(wii_cpu *cpu, unsigned crfd, float a, float b, bool ordered)
{
   uint32_t value = (cpu->xer >> 31) & 1u;
   if (isnan(a) || isnan(b)) {
      value |= 1u;
      if (ordered) {
         cpu->fpscr |= FPSCR_VXSNAN;
      }
   } else if (a < b) {
      value |= 8u;
   } else if (a > b) {
      value |= 4u;
   } else {
      value |= 2u;
   }
   cr_set_field(cpu, crfd, value);
   fpu_update_summary(cpu);
}

/* Whether tw or twi traps: any condition of its TO field holds. */
static bool
trap_condition(unsigned to, uint32_t a, uint32_t b)
{
   const int32_t signed_a = (int32_t) a;
   const int32_t signed_b = (int32_t) b;
   return ((to & 16u) && signed_a < signed_b) || ((to & 8u) && signed_a > signed_b) ||
          ((to & 4u) && a == b) || ((to & 2u) && a < b) || ((to & 1u) && a > b);
}

static wii_halt_reason
take_trap(wii_cpu *cpu)
{
   if (cpu->guest_mode) {
      enter_exception(cpu, VECTOR_PROGRAM, cpu->pc, cpu->msr | SRR1_TRAP);
   } else {
      cpu->halt = WII_HALT_TRAP;
   }
   return cpu->halt;
}

bool
wii_cpu_uses_fpu(uint32_t instruction)
{
   const unsigned xo = (instruction >> 1) & 0x3FFu;

   switch (instruction >> 26) {
   case 4:
      return xo != 1014u; /* all but dcbz_l */
   case 31:
      /* lfsx, lfsux, lfdx, lfdux, stfsx, stfsux, stfdx, stfdux, stfiwx */
      return (xo >= 535u && xo <= 759u && (xo - 535u) % 32u == 0) || xo == 983u;
   case 48: case 49: case 50: case 51: /* lfs, lfsu, lfd, lfdu */
   case 52: case 53: case 54: case 55: /* stfs, stfsu, stfd, stfdu */
   case 56: case 57: case 60: case 61: /* psq_l, psq_lu, psq_st, psq_stu */
   case 59: case 63:
      return true;
   default:
      return false;
   }
}

/* Floating point is off. libogc and the SDK switch it off with each thread
 * switch and load the thread's registers when it first needs them, here. */
static wii_halt_reason
take_fp_unavailable(wii_cpu *cpu)
{
   if (cpu->guest_mode) {
      enter_exception(cpu, VECTOR_FP, cpu->pc, cpu->msr);
   } else {
      cpu->halt = WII_HALT_TRAP;
   }
   return cpu->halt;
}

static wii_halt_reason
unsupported(wii_cpu *cpu)
{
   cpu->unsupported_count++;
   cpu->last_unsupported_pc = cpu->pc;
   cpu_mem_read(cpu, cpu->pc, 4, &cpu->last_unsupported_instruction);
   if (cpu->guest_mode) {
      enter_exception(cpu, VECTOR_PROGRAM, cpu->pc, cpu->msr);
      return cpu->halt;
   }

   cpu->halt = WII_HALT_UNIMPLEMENTED;
   return cpu->halt;
}

/* ---- Instruction cache ------------------------------------------------ */

#define SPR_HID0 1008u
#define SPR_HID2 920u
#define SPR_DMA_L 923u
#define DMA_U_SLOT 0x0Au /* DMA_U (0x39A) */
#define DMA_L_SLOT 0x0Bu /* DMA_L (0x39B) */
#define HID2_LCE 0x10000000u
#define DMA_L_LD 0x10u
#define DMA_L_T 0x02u
#define DMA_L_F 0x01u

/* A locked-cache DMA (750CL user manual, "Locked cache"): DMA_U holds the
 * memory address and the high five bits of the line count, DMA_L the cache
 * address, the low two count bits and the direction. It runs at once, so
 * the queue (HID2[DMAQL]) always reads empty and T clears. */
static void
locked_cache_dma(wii_cpu *cpu)
{
   uint32_t *dma_l = &cpu->spr_high[DMA_L_SLOT];
   const uint32_t dma_u = cpu->spr_high[DMA_U_SLOT];

   if (*dma_l & DMA_L_T) {
      unsigned lines = ((dma_u & 0x1Fu) << 2) | ((*dma_l >> 2) & 3u);
      const uint32_t memory_address = dma_u & ~31u;
      const uint32_t cache_address = *dma_l & ~31u;
      const uint32_t from = (*dma_l & DMA_L_LD) ? memory_address : cache_address;
      const uint32_t to = (*dma_l & DMA_L_LD) ? cache_address : memory_address;
      uint8_t line[32];

      if (lines == 0) {
         lines = 128;
      }
      /* Nearly every DMA lies in one piece of memory at each end. */
      const uint8_t *source = wii_mem_host(cpu->memory, from, lines * 32u);
      uint8_t *target = wii_mem_host(cpu->memory, to, lines * 32u);
      if (source && target) {
         for (unsigned i = 0; i < lines; i++) {
            memmove(target + i * 32u, source + i * 32u, 32u);
         }
         wii_mem_note_write(cpu->memory, to, lines * 32u);
         lines = 0;
      }
      for (unsigned i = 0; i < lines; i++) {
         if (!wii_mem_read_bytes(cpu->memory, from + i * 32u, line, sizeof(line)) ||
             !wii_mem_write_bytes(cpu->memory, to + i * 32u, line, sizeof(line))) {
            break;
         }
      }
   }
   *dma_l &= ~(DMA_L_T | DMA_L_F);
}
#define HID0_SLOT 0x30u /* spr_high index of HID0 (0x3F0) */
#define ICACHE_PHYSICAL 0x1FFFFFE0u

static void
icache_touch(wii_icache *ic, unsigned set, unsigned way)
{
   /* Each node names the half that was used least recently: point it
    * away from the way just used. Bit 0 is the root, bits 1-2 the halves,
    * bits 3-6 the pairs. */
   uint8_t bits = ic->plru[set];
   const unsigned half = way >> 2;
   const unsigned pair = way >> 1;

   bits = (uint8_t) ((bits & ~1u) | (half ^ 1u));
   bits = (uint8_t) ((bits & ~(2u << half)) | (((pair & 1u) ^ 1u) << (1u + half)));
   bits = (uint8_t) ((bits & ~(8u << pair)) | (((way & 1u) ^ 1u) << (3u + pair)));
   ic->plru[set] = bits;
}

static unsigned
icache_victim(const wii_icache *ic, unsigned set)
{
   const uint8_t bits = ic->plru[set];
   const unsigned half = bits & 1u;
   const unsigned pair = half * 2u + ((bits >> (1u + half)) & 1u);

   for (unsigned way = 0; way < WII_ICACHE_WAYS; way++) {
      if ((ic->tag[set][way] & 1u) == 0) {
         return way;
      }
   }
   return pair * 2u + ((bits >> (3u + pair)) & 1u);
}

static void
icache_invalidate_all(wii_icache *ic)
{
   memset(ic->tag, 0, sizeof(ic->tag));
   memset(ic->plru, 0, sizeof(ic->plru));
   ic->last_data = NULL;
}

static void
icache_invalidate_line(wii_icache *ic, uint32_t address)
{
   const uint32_t tag = (address & ICACHE_PHYSICAL) | 1u;
   const unsigned set = (address >> 5) & (WII_ICACHE_SETS - 1u);

   for (unsigned way = 0; way < WII_ICACHE_WAYS; way++) {
      if (ic->tag[set][way] == tag) {
         ic->tag[set][way] = 0;
      }
   }
   ic->last_data = NULL;
}

/* Fetch through the cache: find the line, or fill a way from memory. A
 * line that cannot be read whole is not cached. */
static bool
icache_fetch(wii_cpu *cpu, uint32_t pc, uint32_t *instruction)
{
   wii_icache *ic = &cpu->icache;
   const uint32_t tag = (pc & ICACHE_PHYSICAL) | 1u;
   const unsigned word = (pc >> 2) & (WII_ICACHE_LINE_WORDS - 1u);

   if (ic->last_data && ic->last_tag == tag) {
      *instruction = ic->last_data[word];
      return true;
   }

   const unsigned set = (pc >> 5) & (WII_ICACHE_SETS - 1u);
   unsigned way;
   for (way = 0; way < WII_ICACHE_WAYS; way++) {
      if (ic->tag[set][way] == tag) {
         break;
      }
   }
   if (way == WII_ICACHE_WAYS) {
      uint32_t line[WII_ICACHE_LINE_WORDS];
      const uint32_t base = pc & ~31u;
      for (unsigned i = 0; i < WII_ICACHE_LINE_WORDS; i++) {
         if (!wii_mem_read(cpu->memory, base + i * 4u, 4, &line[i])) {
            return wii_mem_read(cpu->memory, pc, 4, instruction);
         }
      }
      way = icache_victim(ic, set);
      ic->tag[set][way] = tag;
      memcpy(ic->data[set][way], line, sizeof(line));
   }

   icache_touch(ic, set, way);
   ic->last_tag = tag;
   ic->last_data = ic->data[set][way];
   *instruction = ic->last_data[word];
   return true;
}

static bool
fetch_instruction(wii_cpu *cpu, uint32_t pc, uint32_t *instruction)
{
   if ((cpu->spr_high[HID0_SLOT] & WII_HID0_ICE) && pc < 0xC0000000u) {
      return icache_fetch(cpu, pc, instruction);
   }
   return wii_mem_read(cpu->memory, pc, 4, instruction);
}

bool
wii_cpu_peek_instruction(const wii_cpu *cpu, uint32_t pc, uint32_t *instruction)
{
   if ((cpu->spr_high[HID0_SLOT] & WII_HID0_ICE) && pc < 0xC0000000u) {
      const wii_icache *ic = &cpu->icache;
      const uint32_t tag = (pc & ICACHE_PHYSICAL) | 1u;
      const unsigned set = (pc >> 5) & (WII_ICACHE_SETS - 1u);
      for (unsigned way = 0; way < WII_ICACHE_WAYS; way++) {
         if (ic->tag[set][way] == tag) {
            *instruction = ic->data[set][way][(pc >> 2) & (WII_ICACHE_LINE_WORDS - 1u)];
            return true;
         }
      }
   }
   return wii_mem_read(cpu->memory, pc, 4, instruction);
}

void
wii_cpu_cache_instructions(wii_cpu *cpu, uint32_t pc, unsigned count)
{
   const uint32_t end = pc + count * 4u;
   uint32_t instruction;
   for (uint32_t at = pc; at < end; at = (at & ~31u) + 32u) {
      (void) fetch_instruction(cpu, at, &instruction);
   }
}

static uint32_t *
high_spr_slot(wii_cpu *cpu, unsigned spr)
{
   if (spr >= 0x390u && spr <= 0x3BFu) {
      return &cpu->spr_high[spr - 0x390u];
   }
   if (spr >= 0x3F0u && spr <= 0x3FFu) {
      return &cpu->spr_high[0x30u + (spr - 0x3F0u)];
   }
   return NULL;
}

static uint32_t *
bat_slot(wii_cpu *cpu, unsigned spr)
{
   if (spr >= 0x210u && spr <= 0x217u) {
      const unsigned index = spr - 0x210u;
      return &cpu->ibat[index / 2][index % 2];
   }
   if (spr >= 0x230u && spr <= 0x237u) {
      const unsigned index = spr - 0x230u;
      return &cpu->ibat[4 + index / 2][index % 2];
   }
   if (spr >= 0x218u && spr <= 0x21Fu) {
      const unsigned index = spr - 0x218u;
      return &cpu->dbat[index / 2][index % 2];
   }
   if (spr >= 0x238u && spr <= 0x23Fu) {
      const unsigned index = spr - 0x238u;
      return &cpu->dbat[4 + index / 2][index % 2];
   }
   return NULL;
}

static bool
branch_condition(wii_cpu *cpu, unsigned bo, unsigned bi, bool *taken)
{
   /* Bit 0 is the branch-prediction hint, not part of the condition. */
   bo &= ~1u;
   switch (bo) {
   case 16: /* bdnz */
      cpu->ctr--;
      *taken = cpu->ctr != 0;
      return true;
   case 18: /* bdz */
      cpu->ctr--;
      *taken = cpu->ctr == 0;
      return true;
   case 12: /* beq / bt */
      *taken = cr_get(cpu, bi) != 0;
      return true;
   case 4: /* bne / bf */
      *taken = cr_get(cpu, bi) == 0;
      return true;
   case 20: /* unconditional */
      *taken = true;
      return true;
   default:
      return false;
   }
}

void
wii_cpu_init(wii_cpu *cpu, wii_memory *memory, uint32_t entry)
{
   memset(cpu, 0, sizeof(*cpu));
   cpu->memory = memory;
   cpu->pc = entry;
   cpu->halt = WII_HALT_NONE;
   cpu->sc_halts = true;
   cpu->msr = WII_MSR_FP; /* as a loader leaves it */
}

void
wii_cpu_set_guest_mode(wii_cpu *cpu, bool guest)
{
   if (cpu) {
      cpu->guest_mode = guest;
      cpu->sc_halts = !guest;
   }
}

void
wii_cpu_set_sc_halt(wii_cpu *cpu, bool halt)
{
   if (cpu) {
      cpu->sc_halts = halt;
      cpu->sc_exit_only = false;
   }
}

void
wii_cpu_set_sc_exit(wii_cpu *cpu)
{
   if (cpu) {
      cpu->sc_halts = true;
      cpu->sc_exit_only = true;
   }
}

/* An exit sc: the marker in r0, or no guest handler at the vector. */
static bool
sc_is_exit(wii_cpu *cpu)
{
   uint32_t handler = 0;
   if (cpu->gpr[0] == WII_SC_EXIT_MARKER) {
      return true;
   }
   return !wii_mem_read(cpu->memory, 0x80000000u | VECTOR_SYSCALL, 4, &handler) || handler == 0;
}

void
wii_cpu_attach_irq(wii_cpu *cpu, wii_irq *irq)
{
   if (cpu) {
      cpu->irq = irq;
   }
}

void
wii_cpu_set_tick(wii_cpu *cpu, void (*tick)(void *ctx), void *ctx)
{
   if (cpu) {
      cpu->tick = tick;
      cpu->tick_ctx = ctx;
   }
}

void
wii_cpu_set_idle(wii_cpu *cpu, uint64_t (*idle)(void *ctx), void *ctx)
{
   if (cpu) {
      cpu->idle = idle;
      cpu->idle_ctx = ctx;
   }
}

void
wii_cpu_advance(wii_cpu *cpu, uint32_t instructions)
{
   const uint64_t total = (uint64_t) cpu->tb_phase + instructions;
   const uint64_t ticks = total / WII_CPU_INSTRUCTIONS_PER_TICK;

   cpu->tb_phase = (uint32_t) (total % WII_CPU_INSTRUCTIONS_PER_TICK);
   if (ticks == 0) {
      return;
   }
   cpu->tb += ticks;
   if (cpu->guest_mode && cpu->dec > 0) {
      if (cpu->dec > ticks) {
         cpu->dec -= (uint32_t) ticks;
      } else {
         cpu->dec = 0;
         cpu->dec_pending = true;
      }
   }
}

uint32_t
wii_cpu_instructions_to_decrementer(const wii_cpu *cpu)
{
   if (!cpu->guest_mode || cpu->dec == 0) {
      return UINT32_MAX;
   }
   const uint64_t left =
      (uint64_t) cpu->dec * WII_CPU_INSTRUCTIONS_PER_TICK - cpu->tb_phase;
   return left > UINT32_MAX ? UINT32_MAX : (uint32_t) left;
}

bool
wii_cpu_idle_poll_loop(const uint32_t words[3])
{
   if (!words) {
      return false;
   }
   const uint32_t load = words[0];
   const uint32_t compare = words[1];
   const uint32_t branch = words[2];

   /* lwz (32), lbz (34) or lhz (40) rD, d(rA), with rA != rD. */
   const unsigned load_op = load >> 26;
   const unsigned rd = (load >> 21) & 31u;
   if ((load_op != 32u && load_op != 34u && load_op != 40u) || ((load >> 16) & 31u) == rd) {
      return false;
   }
   /* cmpwi (11) or cmplwi (10) crfD, rD, 0, word compare (L = 0). */
   const unsigned compare_op = compare >> 26;
   const unsigned crf = (compare >> 23) & 7u;
   if ((compare_op != 10u && compare_op != 11u) || ((compare >> 21) & 1u) ||
       ((compare >> 16) & 31u) != rd || (compare & 0xFFFFu) != 0) {
      return false;
   }
   /* bc to the load (BD -8, relative, no link) on crfD's EQ bit, branching
    * if true (BO 0b0110y) or false (BO 0b0010y). */
   const unsigned bo = (branch >> 21) & 0x1Eu;
   return (branch >> 26) == 16u && (bo == 12u || bo == 4u) &&
          ((branch >> 16) & 31u) == crf * 4u + 2u && (branch & 0xFFFFu) == 0xFFF8u;
}

/* Whether a polled address is RAM, MEM1 or MEM2 through the default BATs,
 * cached or not. A device register can change without an interrupt. */
static bool
idle_poll_address_is_ram(uint32_t address)
{
   const uint32_t segment = address & 0xE0000000u;
   if (segment != 0x80000000u && segment != 0xC0000000u) {
      return false;
   }
   const uint32_t physical = address & 0x1FFFFFFFu;
   return physical < 0x01800000u || (physical >= 0x10000000u && physical < 0x14000000u);
}

/* `b .` with external interrupts on: move the timebase to the next event.
 * The device tick in a later step then sees tb at the event and raises it. */
static void
idle_skip(wii_cpu *cpu)
{
   uint64_t target = cpu->idle(cpu->idle_ctx);
   if (target > cpu->tb + WII_CPU_IDLE_MAX_SKIP) {
      target = cpu->tb + WII_CPU_IDLE_MAX_SKIP;
   }
   if (target <= cpu->tb) {
      return;
   }
   uint64_t skip = target - cpu->tb;
   if (cpu->dec > 0 && skip >= cpu->dec) {
      /* Leave the last tick to the step that delivers the decrementer. */
      skip = cpu->dec - 1u;
      if (skip == 0) {
         return;
      }
   }
   cpu->tb += skip;
   if (cpu->dec > 0) {
      cpu->dec -= (uint32_t) skip;
   }
   cpu->idle_skips++;
   cpu->idle_ticks += skip;
}

bool
wii_cpu_read_memory(wii_cpu *cpu,
                    uint32_t address,
                    unsigned size,
                    uint32_t *value)
{
   if (!cpu || !value) {
      return false;
   }
   return cpu_mem_read(cpu, address, size, value);
}

bool
wii_cpu_write_memory(wii_cpu *cpu,
                     uint32_t address,
                     unsigned size,
                     uint32_t value)
{
   if (!cpu) {
      return false;
   }
   return cpu_mem_write(cpu, address, size, value);
}

/* The floating-point loads and stores. `kind` is the primary opcode minus
 * 48 (bit 0 is the update form and is ignored here): 0/1 lfs, 2/3 lfd,
 * 4/5 stfs, 6/7 stfd. The indexed opcode-31 forms map onto the same kinds. */
static bool
fp_memory_access(wii_cpu *cpu, unsigned kind, unsigned fr, uint32_t address)
{
   switch (kind >> 1) {
   case 0: { /* lfs: Broadway loads a single into both paired-single slots */
      uint32_t bits = 0;
      if (!cpu_mem_read(cpu, address, 4, &bits)) {
         return false;
      }
      float value;
      memcpy(&value, &bits, sizeof(value));
      cpu->fpr[fr] = (double) value;
      cpu->ps1[fr] = cpu->fpr[fr];
      return true;
   }
   case 1: { /* lfd */
      uint64_t bits = 0;
      if (!cpu_mem_read64(cpu, address, &bits)) {
         return false;
      }
      memcpy(&cpu->fpr[fr], &bits, sizeof(bits));
      return true;
   }
   case 2: { /* stfs */
      const float value = (float) cpu->fpr[fr];
      uint32_t bits = 0;
      memcpy(&bits, &value, sizeof(bits));
      return cpu_mem_write(cpu, address, 4, bits);
   }
   default: { /* stfd */
      uint64_t bits = 0;
      memcpy(&bits, &cpu->fpr[fr], sizeof(bits));
      return cpu_mem_write64(cpu, address, bits);
   }
   }
}

bool
wii_cpu_fp_memory(wii_cpu *cpu, unsigned kind, unsigned fr, uint32_t address)
{
   if (!cpu || kind > 7u || fr >= 32u) {
      return false;
   }
   return fp_memory_access(cpu, kind, fr, address);
}

unsigned
wii_cpu_step_unblocked(wii_cpu *cpu)
{
   const uint32_t start = cpu->pc;
   uint32_t loop[3];
   const bool poll = wii_cpu_peek_instruction(cpu, start, &loop[0]) &&
                     wii_cpu_peek_instruction(cpu, start + 4u, &loop[1]) &&
                     wii_cpu_peek_instruction(cpu, start + 8u, &loop[2]) &&
                     wii_cpu_idle_poll_loop(loop);
   unsigned steps = 1;

   while (wii_cpu_step(cpu) == WII_HALT_NONE && poll && steps < 3u &&
          cpu->pc == start + steps * 4u) {
      steps++;
   }
   return steps;
}

wii_halt_reason
wii_cpu_step(wii_cpu *cpu)
{
   uint32_t instruction;

   if (!cpu || !cpu->memory) {
      return WII_HALT_MEMORY_FAULT;
   }
   if (cpu->halt != WII_HALT_NONE) {
      return cpu->halt;
   }

   if (cpu->tick) {
      cpu->tick(cpu->tick_ctx);
   }

   if (cpu->guest_mode && !cpu->in_irq && cpu->irq &&
       (cpu->msr & WII_MSR_EE) && wii_irq_pending(cpu->irq)) {
      cpu->in_irq = true;
      enter_exception(cpu, VECTOR_EXTERNAL, cpu->pc, cpu->msr);
      return cpu->halt;
   }

   wii_cpu_advance(cpu, 1);

   if (cpu->guest_mode && cpu->dec_pending && (cpu->msr & WII_MSR_EE)) {
      cpu->dec_pending = false;
      enter_exception(cpu, VECTOR_DECREMENTER, cpu->pc, cpu->msr);
      return cpu->halt;
   }

   if (!fetch_instruction(cpu, cpu->pc, &instruction)) {
      if (cpu->guest_mode) {
         enter_exception(cpu, VECTOR_ISI, cpu->pc, cpu->msr);
         return cpu->halt;
      }
      cpu->halt = WII_HALT_MEMORY_FAULT;
      return cpu->halt;
   }

   cpu->instructions++;
   return wii_cpu_execute(cpu, instruction);
}

wii_halt_reason
wii_cpu_execute(wii_cpu *cpu, uint32_t instruction)
{
   uint32_t next_pc;
   unsigned opcode;
   unsigned rd;
   unsigned ra;
   unsigned rb;
   uint32_t simm;
   uint32_t uimm;
   uint32_t fpscr_before;

   if (!cpu || !cpu->memory) {
      return WII_HALT_MEMORY_FAULT;
   }
   if (cpu->halt != WII_HALT_NONE) {
      return cpu->halt;
   }

   cpu->last_instruction = instruction;
   if ((cpu->msr & WII_MSR_FP) == 0 && wii_cpu_uses_fpu(instruction)) {
      return take_fp_unavailable(cpu);
   }
   fpscr_before = cpu->fpscr;

   opcode = instruction >> 26;
   rd = (instruction >> 21) & 0x1F;
   ra = (instruction >> 16) & 0x1F;
   rb = (instruction >> 11) & 0x1F;
   simm = sign_extend16(instruction);
   uimm = instruction & 0xFFFFu;
   next_pc = cpu->pc + 4;

   switch (opcode) {
   case 14: /* addi / li */
      cpu->gpr[rd] = (ra ? cpu->gpr[ra] : 0u) + simm;
      break;

   case 15: /* addis / lis */
      cpu->gpr[rd] = (ra ? cpu->gpr[ra] : 0u) + (simm << 16);
      break;

   case 12: { /* addic: rA, never rA|0 (r0 is read) */
      const uint64_t sum = (uint64_t) cpu->gpr[ra] +
                           (uint32_t) (int32_t) (int16_t) (instruction & 0xFFFFu);
      cpu->gpr[rd] = (uint32_t) sum;
      set_xer_ca(cpu, (sum >> 32) != 0);
      break;
   }

   case 13: { /* addic. */
      const uint64_t sum = (uint64_t) cpu->gpr[ra] +
                           (uint32_t) (int32_t) (int16_t) (instruction & 0xFFFFu);
      cpu->gpr[rd] = (uint32_t) sum;
      set_xer_ca(cpu, (sum >> 32) != 0);
      cr_set0(cpu, cpu->gpr[rd]);
      break;
   }

   case 8: { /* subfic */
      const uint64_t sum = (uint64_t) (uint32_t) (int32_t) (int16_t) (instruction & 0xFFFFu) +
                           (uint32_t) ~cpu->gpr[ra] + 1u;
      cpu->gpr[rd] = (uint32_t) sum;
      set_xer_ca(cpu, (sum >> 32) != 0);
      break;
   }

   case 4: { /* paired-single ALU and indexed quantized accesses */
      const unsigned xo_full = (instruction >> 1) & 0x3FFu;
      const unsigned xo = xo_full & 0x1Fu;
      const unsigned fd = rd;
      const unsigned fa = ra;
      const unsigned fb = rb;
      const unsigned fc = (instruction >> 6) & 0x1Fu;

      /* Unary, compare and merge forms use the full ten-bit extended
       * opcode; the multiply/sum forms keep their FRC operand in bits 6-10,
       * so their opcode is only the low five bits. */
      if (xo_full == 40 || xo_full == 136 ||
          xo_full == 264 || xo_full == 72) {
         if (xo_full == 40) {
            cpu_ps_move(cpu, fd, -cpu_ps0(cpu, fb), -cpu_ps1(cpu, fb));
         } else if (xo_full == 136) {
            cpu_ps_move(cpu, fd, -fabsf(cpu_ps0(cpu, fb)),
                         -fabsf(cpu_ps1(cpu, fb)));
         } else if (xo_full == 264) {
            cpu_ps_move(cpu, fd, fabsf(cpu_ps0(cpu, fb)),
                         fabsf(cpu_ps1(cpu, fb)));
         } else {
            cpu_ps_move(cpu, fd, cpu_ps0(cpu, fb), cpu_ps1(cpu, fb));
         }
         break;
      }
      if (xo_full == 528 || xo_full == 560 ||
          xo_full == 592 || xo_full == 624) {
         if (xo_full == 528) {
            cpu_ps_move(cpu, fd, cpu_ps0(cpu, fa), cpu_ps0(cpu, fb));
         } else if (xo_full == 560) {
            cpu_ps_move(cpu, fd, cpu_ps0(cpu, fa), cpu_ps1(cpu, fb));
         } else if (xo_full == 592) {
            cpu_ps_move(cpu, fd, cpu_ps1(cpu, fa), cpu_ps0(cpu, fb));
         } else {
            cpu_ps_move(cpu, fd, cpu_ps1(cpu, fa), cpu_ps1(cpu, fb));
         }
         break;
      }
      if (xo_full == 0 || xo_full == 32 ||
          xo_full == 64 || xo_full == 96) {
         const unsigned crfd = (instruction >> 23) & 7u;
         const bool lane1 = (xo_full == 64 || xo_full == 96);
         const bool ordered = (xo_full == 32 || xo_full == 96);
         cpu_ps_compare(cpu, crfd,
                        lane1 ? cpu_ps1(cpu, fa) : cpu_ps0(cpu, fa),
                        lane1 ? cpu_ps1(cpu, fb) : cpu_ps0(cpu, fb),
                        ordered);
         break;
      }
      /* The indexed quantized forms keep W and I in bits 21-24, so only
       * the low six bits are their opcode. */
      const unsigned xo_psq = xo_full & 0x3Fu;
      if (xo_psq == 6 || xo_psq == 7 || xo_psq == 38 || xo_psq == 39) {
         const bool one = ((instruction >> 10) & 1u) != 0;
         const unsigned gqr = (instruction >> 7) & 7u;
         const bool update = (xo_psq == 38 || xo_psq == 39);
         const uint32_t address = (update || fa ? cpu->gpr[fa] : 0u) +
                                  cpu->gpr[fb];
         const bool ok = (xo_psq == 6 || xo_psq == 38)
            ? cpu_psq_load(cpu, address, fd, gqr, one)
            : cpu_psq_store(cpu, address, fd, gqr, one);
         if (!ok) {
            return cpu->halt;
         }
         if (update) {
            cpu->gpr[fa] = address;
         }
         break;
      }
      if (xo_full == 1014) {
         const uint32_t address = ((fa ? cpu->gpr[fa] : 0u) +
                                   cpu->gpr[fb]) & ~31u;
         for (unsigned offset = 0; offset < 32; offset += 4) {
            if (!cpu_mem_write(cpu, address + offset, 4, 0)) {
               return cpu->halt;
            }
         }
         break;
      }

      switch (xo) {
      case 20: { /* ps_sub */
         const double a0 = cpu_ps0(cpu, fa);
         const double a1 = cpu_ps1(cpu, fa);
         const double b0 = cpu_ps0(cpu, fb);
         const double b1 = cpu_ps1(cpu, fb);
         const double r0 = a0 - b0;
         const double r1 = a1 - b1;
         fpu_ps_flag_add(cpu, a0, b0, r0, a1, b1, r1);
         cpu_ps_store_rounded(cpu, fd, r0, r1);
         break;
      }
      case 21: { /* ps_add */
         const double a0 = cpu_ps0(cpu, fa);
         const double a1 = cpu_ps1(cpu, fa);
         const double b0 = cpu_ps0(cpu, fb);
         const double b1 = cpu_ps1(cpu, fb);
         const double r0 = a0 + b0;
         const double r1 = a1 + b1;
         fpu_ps_flag_add(cpu, a0, b0, r0, a1, b1, r1);
         cpu_ps_store_rounded(cpu, fd, r0, r1);
         break;
      }
      case 25: { /* ps_mul: FRA * FRC */
         const double a0 = cpu_ps0(cpu, fa);
         const double a1 = cpu_ps1(cpu, fa);
         const double c0 = cpu_ps0(cpu, fc);
         const double c1 = cpu_ps1(cpu, fc);
         const double r0 = a0 * c0;
         const double r1 = a1 * c1;
         fpu_ps_flag_mul(cpu, a0, c0, r0, a1, c1, r1);
         cpu_ps_store_rounded(cpu, fd, r0, r1);
         break;
      }
      case 12: { /* ps_muls0: FRA * FRC.ps0 */
         const double a0 = cpu_ps0(cpu, fa);
         const double a1 = cpu_ps1(cpu, fa);
         const double scalar = cpu_ps0(cpu, fc);
         const double r0 = a0 * scalar;
         const double r1 = a1 * scalar;
         fpu_ps_flag_mul(cpu, a0, scalar, r0, a1, scalar, r1);
         cpu_ps_store_rounded(cpu, fd, r0, r1);
         break;
      }
      case 13: { /* ps_muls1: FRA * FRC.ps1 */
         const double a0 = cpu_ps0(cpu, fa);
         const double a1 = cpu_ps1(cpu, fa);
         const double scalar = cpu_ps1(cpu, fc);
         const double r0 = a0 * scalar;
         const double r1 = a1 * scalar;
         fpu_ps_flag_mul(cpu, a0, scalar, r0, a1, scalar, r1);
         cpu_ps_store_rounded(cpu, fd, r0, r1);
         break;
      }
      case 18: { /* ps_div */
         const double a0 = cpu_ps0(cpu, fa);
         const double a1 = cpu_ps1(cpu, fa);
         const double b0 = cpu_ps0(cpu, fb);
         const double b1 = cpu_ps1(cpu, fb);
         const double r0 = a0 / b0;
         const double r1 = a1 / b1;
         fpu_ps_flag_div(cpu, a0, b0, r0, a1, b1, r1);
         cpu_ps_store_rounded(cpu, fd, r0, r1);
         break;
      }
      case 23: { /* ps_sel */
         const float a0 = cpu_ps0(cpu, fa);
         const float a1 = cpu_ps1(cpu, fa);
         cpu_ps_move(cpu, fd,
                      a0 >= 0.0f ? cpu_ps0(cpu, fc) : cpu_ps0(cpu, fb),
                      a1 >= 0.0f ? cpu_ps1(cpu, fc) : cpu_ps1(cpu, fb));
         break;
      }
      case 28: /* ps_msub: FRA * FRC - FRB */
      case 29: /* ps_madd: FRA * FRC + FRB */
      case 30: /* ps_nmsub */
      case 31: { /* ps_nmadd */
         const double a0 = cpu_ps0(cpu, fa);
         const double a1 = cpu_ps1(cpu, fa);
         const double c0 = cpu_ps0(cpu, fc);
         const double c1 = cpu_ps1(cpu, fc);
         const double b0 = cpu_ps0(cpu, fb);
         const double b1 = cpu_ps1(cpu, fb);
         double result0 = a0 * c0;
         double result1 = a1 * c1;
         if (xo == 29 || xo == 31) {
            result0 += b0;
            result1 += b1;
         } else {
            result0 -= b0;
            result1 -= b1;
         }
         if (xo == 30 || xo == 31) {
            result0 = -result0;
            result1 = -result1;
         }
         fpu_ps_flag_fused(cpu, a0, c0, b0, result0, a1, c1, b1, result1);
         cpu_ps_store_rounded(cpu, fd, result0, result1);
         break;
      }
      case 14: /* ps_madds0 */
      case 15: { /* ps_madds1 */
         const double a0 = cpu_ps0(cpu, fa);
         const double a1 = cpu_ps1(cpu, fa);
         const double b0 = cpu_ps0(cpu, fb);
         const double b1 = cpu_ps1(cpu, fb);
         const double scalar = xo == 14 ? cpu_ps0(cpu, fc) : cpu_ps1(cpu, fc);
         const double r0 = a0 * scalar + b0;
         const double r1 = a1 * scalar + b1;
         fpu_ps_flag_fused(cpu, a0, scalar, b0, r0, a1, scalar, b1, r1);
         cpu_ps_store_rounded(cpu, fd, r0, r1);
         break;
      }
      case 10: { /* ps_sum0 */
         const double a0 = cpu_ps0(cpu, fa);
         const double b1 = cpu_ps1(cpu, fb);
         const double r0 = a0 + b1;
         const double r1 = cpu_ps1(cpu, fc);
         fpu_ps_flag_add(cpu, a0, b1, r0, 0.0, 0.0, 0.0);
         cpu_ps_store_rounded(cpu, fd, r0, r1);
         break;
      }
      case 11: { /* ps_sum1 */
         const double a0 = cpu_ps0(cpu, fa);
         const double b1 = cpu_ps1(cpu, fb);
         const double r0 = cpu_ps0(cpu, fc);
         const double r1 = a0 + b1;
         fpu_ps_flag_add(cpu, 0.0, 0.0, 0.0, a0, b1, r1);
         cpu_ps_store_rounded(cpu, fd, r0, r1);
         break;
      }
      case 24: { /* ps_res */
         const float x0 = cpu_ps0(cpu, fb);
         const float x1 = cpu_ps1(cpu, fb);
         fpu_flag_snan(cpu, x0);
         fpu_flag_snan(cpu, x1);
         if (x0 == 0.0f || x1 == 0.0f) {
            cpu->fpscr |= FPSCR_ZX;
         }
         cpu_ps_store(cpu, fd,
                      (float) wii_fpu_reciprocal_estimate(x0),
                      (float) wii_fpu_reciprocal_estimate(x1));
         break;
      }
      case 26: { /* ps_rsqrte */
         const float x0 = cpu_ps0(cpu, fb);
         const float x1 = cpu_ps1(cpu, fb);
         fpu_flag_snan(cpu, x0);
         fpu_flag_snan(cpu, x1);
         if (x0 < 0.0f || x1 < 0.0f) {
            cpu->fpscr |= FPSCR_VXSQRT;
         }
         if (x0 == 0.0f || x1 == 0.0f) {
            cpu->fpscr |= FPSCR_ZX;
         }
         cpu_ps_store(cpu, fd,
                      (float) wii_fpu_rsqrt_estimate(x0),
                      (float) wii_fpu_rsqrt_estimate(x1));
         break;
      }
      default:
         return unsupported(cpu);
      }
      break;
   }

   case 3: /* twi */
      if (trap_condition(rd, cpu->gpr[ra], (uint32_t) (int32_t) (int16_t) (instruction & 0xFFFFu))) {
         return take_trap(cpu);
      }
      break;

   case 7: /* mulli */
      cpu->gpr[rd] = cpu->gpr[ra] * simm;
      break;

   case 11: { /* cmpi / cmpwi */
      const unsigned crfd = (instruction >> 23) & 7;
      const int32_t a = (int32_t) cpu->gpr[ra];
      const int32_t b = (int32_t) (int16_t) (instruction & 0xFFFFu);
      cr_set_field(cpu, crfd,
                   ((a < b) ? 8u : 0u) | ((a > b) ? 4u : 0u) |
                   ((a == b) ? 2u : 0u) | ((cpu->xer >> 31) & 1u));
      break;
   }

   case 10: { /* cmpli / cmplwi */
      const unsigned crfd = (instruction >> 23) & 7;
      const uint32_t a = cpu->gpr[ra];
      const uint32_t b = instruction & 0xFFFFu;
      cr_set_field(cpu, crfd,
                   ((a < b) ? 8u : 0u) | ((a > b) ? 4u : 0u) |
                   ((a == b) ? 2u : 0u) | ((cpu->xer >> 31) & 1u));
      break;
   }

   case 24: /* ori */
      cpu->gpr[ra] = cpu->gpr[rd] | uimm;
      break;
   case 25: /* oris */
      cpu->gpr[ra] = cpu->gpr[rd] | (uimm << 16);
      break;
   case 26: /* xori */
      cpu->gpr[ra] = cpu->gpr[rd] ^ uimm;
      break;
   case 27: /* xoris */
      cpu->gpr[ra] = cpu->gpr[rd] ^ (uimm << 16);
      break;
   case 28: /* andi. */
      cpu->gpr[ra] = cpu->gpr[rd] & uimm;
      cr_set0(cpu, cpu->gpr[ra]);
      break;
   case 29: /* andis. */
      cpu->gpr[ra] = cpu->gpr[rd] & (uimm << 16);
      cr_set0(cpu, cpu->gpr[ra]);
      break;

   case 32: /* lwz */
   case 33: /* lwzu */
   case 34: /* lbz */
   case 35: /* lbzu */
   case 40: /* lhz */
   case 41: /* lhzu */
   case 42: /* lha */
   case 43: /* lhau */ {
      const uint32_t address = effective_address(cpu, ra, simm);
      const unsigned size = (opcode == 32 || opcode == 33) ? 4 :
                            (opcode == 34 || opcode == 35) ? 1 :
                            (opcode == 40 || opcode == 41) ? 2 : 2;
      uint32_t value;

      if (!cpu_mem_read(cpu, address, size, &value)) {
         return cpu->halt;
      }
      if (size == 1) {
         value &= 0xFFu;
      } else if (size == 2 && (opcode == 42 || opcode == 43)) {
         value = (uint32_t) (int32_t) (int16_t) (value & 0xFFFFu);
      } else if (size == 2) {
         value &= 0xFFFFu;
      }
      cpu->gpr[rd] = value;
      if (opcode == 33 || opcode == 35 || opcode == 41 || opcode == 43) {
         cpu->gpr[ra] = address;
      }
      break;
   }

   case 36: /* stw */
   case 37: /* stwu */
   case 38: /* stb */
   case 39: /* stbu */
   case 44: /* sth */
   case 45: /* sthu */ {
      const uint32_t address = effective_address(cpu, ra, simm);
      const unsigned size = (opcode == 36 || opcode == 37) ? 4 :
                            (opcode == 38 || opcode == 39) ? 1 : 2;
      if (!cpu_mem_write(cpu, address, size, cpu->gpr[rd])) {
         return cpu->halt;
      }
      if (opcode == 37 || opcode == 39 || opcode == 45) {
         cpu->gpr[ra] = address;
      }
      break;
   }

   case 46: { /* lmw */
      const uint32_t address = effective_address(cpu, ra, simm);
      for (unsigned i = rd; i < 32; i++) {
         uint32_t value;
         if (!cpu_mem_read(cpu, address + (i - rd) * 4, 4, &value)) {
            return cpu->halt;
         }
         cpu->gpr[i] = value;
      }
      break;
   }

   case 47: { /* stmw */
      const uint32_t address = effective_address(cpu, ra, simm);
      for (unsigned i = rd; i < 32; i++) {
         if (!cpu_mem_write(cpu, address + (i - rd) * 4, 4, cpu->gpr[i])) {
            return cpu->halt;
         }
      }
      break;
   }

   case 56:   /* psq_l */
   case 57:   /* psq_lu */
   case 60:   /* psq_st */
   case 61: { /* psq_stu */
      /* Broadway paired-single quantized load/store: W (bit 16) selects one
       * element instead of two, I (bits 17-19) selects the GQR and d is a
       * signed 12-bit displacement. libogc's matrix loaders use these. */
      const bool one = ((instruction >> 15) & 1u) != 0;
      const unsigned gqr = (instruction >> 12) & 7u;
      const uint32_t d = (instruction & 0x800u) ? (instruction | 0xFFFFF000u)
                                                : (instruction & 0xFFFu);
      const bool update = opcode == 57 || opcode == 61;
      const uint32_t address = (update || ra ? cpu->gpr[ra] : 0u) + d;
      const bool ok = (opcode == 56 || opcode == 57)
         ? cpu_psq_load(cpu, address, rd, gqr, one)
         : cpu_psq_store(cpu, address, rd, gqr, one);
      if (!ok) {
         return cpu->halt;
      }
      if (update) {
         cpu->gpr[ra] = address;
      }
      break;
   }

   case 48: /* lfs */
   case 49: /* lfsu */
   case 50: /* lfd */
   case 51: /* lfdu */
   case 52: /* stfs */
   case 53: /* stfsu */
   case 54: /* stfd */
   case 55: { /* stfdu */
      const uint32_t address = effective_address(cpu, ra, simm);
      if (!fp_memory_access(cpu, opcode - 48u, rd, address)) {
         return cpu->halt;
      }
      if ((opcode & 1u) && ra) {
         cpu->gpr[ra] = address;
      }
      break;
   }

   case 59:   /* single-precision arithmetic */
   case 63: { /* double-precision arithmetic and FPU control */
      const unsigned xo = (instruction >> 1) & 0x3FFu;
      const unsigned arithmetic_xo = xo & 0x1Fu;
      const unsigned frd = (instruction >> 21) & 0x1Fu;
      const unsigned fra = (instruction >> 16) & 0x1Fu;
      /* A-form assembly names the third operand FRC and the fourth FRB. */
      const unsigned frc = (instruction >> 11) & 0x1Fu;
      const unsigned frb = (instruction >> 6) & 0x1Fu;

      /* A-form arithmetic: fadd, fsub, fmul, fdiv, the fused operations,
       * fsel, fres and frsqrte. Opcode 59 selects the single-precision
       * variant; the estimate instructions are single-precision by design. */
      if (arithmetic_xo == 18 || arithmetic_xo == 20 ||
          arithmetic_xo == 21 || arithmetic_xo == 23 ||
          arithmetic_xo == 24 || arithmetic_xo == 25 ||
          arithmetic_xo == 26 || arithmetic_xo == 28 ||
          arithmetic_xo == 29 || arithmetic_xo == 30 ||
          arithmetic_xo == 31) {
         const double a = cpu->fpr[fra];
         const double b = cpu->fpr[frc];
         const double c = cpu->fpr[frb];
         const double product = a * c;
         double result = 0.0;
         bool single = opcode == 59;
         bool overflow_operands = false;

         switch (arithmetic_xo) {
         case 18: /* fdiv / fdivs */
            fpu_flag_snan(cpu, a);
            fpu_flag_snan(cpu, b);
            result = a / b;
            overflow_operands = isfinite(a) && isfinite(b);
            if (!single && isfinite(a) && isfinite(b)) {
               if (result == 0.0 && a != 0.0) {
                  cpu->fpscr |= FPSCR_UX | FPSCR_XX;
               } else if (isfinite(result) && result != 0.0 &&
                          fabs(result) < 1e300 && fabs(b) < 1e300) {
                  const double p = result * b;
                  const double pe = fpu_two_product_error(result, b, p);
                  fpu_note_double_rounding(cpu, result, ((a - p) - pe) != 0.0);
               }
            }
            if (isinf(result) && b == 0.0) {
               cpu->fpscr |= FPSCR_ZX;
            } else if (isnan(result)) {
               if (b == 0.0) {
                  cpu->fpscr |= FPSCR_VXZDZ;
               } else if (isinf(a) && isinf(b)) {
                  cpu->fpscr |= FPSCR_VXIDI;
               }
            }
            break;
         case 20: /* fsub / fsubs */
            fpu_flag_snan(cpu, a);
            fpu_flag_snan(cpu, b);
            result = a - b;
            overflow_operands = isfinite(a) && isfinite(b);
            if (!single && isfinite(result)) {
               /* TwoSum wants the operand that was added: -b for fsub. */
               fpu_note_double_rounding(
                  cpu, result, fpu_two_sum_error(a, -b, result) != 0.0);
            }
            if (isnan(result) && !isnan(a) && !isnan(b)) {
               cpu->fpscr |= FPSCR_VXISI;
            }
            break;
         case 21: /* fadd / fadds */
            fpu_flag_snan(cpu, a);
            fpu_flag_snan(cpu, b);
            result = a + b;
            overflow_operands = isfinite(a) && isfinite(b);
            if (!single && isfinite(result)) {
               fpu_note_double_rounding(
                  cpu, result, fpu_two_sum_error(a, b, result) != 0.0);
            }
            if (isnan(result) && !isnan(a) && !isnan(b)) {
               cpu->fpscr |= FPSCR_VXISI;
            }
            break;
         case 23: /* fsel */
            cpu->fpr[frd] = (a >= 0.0) ? c : b;
            cpu->pc = next_pc;
            return cpu->halt; /* no FPSCR change */
         case 24: /* fres */
            single = true;
            fpu_flag_snan(cpu, b);
            if (b == 0.0) {
               cpu->fpscr |= FPSCR_ZX;
            }
            result = wii_fpu_reciprocal_estimate(b);
            break;
         case 25: /* fmul / fmuls: frA * frC; the FRB field is unused */
            fpu_flag_snan(cpu, a);
            fpu_flag_snan(cpu, c);
            result = a * c;
            overflow_operands = isfinite(a) && isfinite(c);
            if (!single && isfinite(a) && isfinite(c)) {
               if (result == 0.0 && a != 0.0 && c != 0.0) {
                  cpu->fpscr |= FPSCR_UX | FPSCR_XX;
               } else if (isfinite(result) && result != 0.0 &&
                          fabs(a) < 1e300 && fabs(c) < 1e300) {
                  fpu_note_double_rounding(
                     cpu, result,
                     fpu_two_product_error(a, c, result) != 0.0);
               }
            }
            if (isnan(result) && !isnan(a) && !isnan(c)) {
               cpu->fpscr |= FPSCR_VXIMZ;
            }
            break;
         case 26: /* frsqrte */
            single = true;
            fpu_flag_snan(cpu, b);
            if (b < 0.0) {
               cpu->fpscr |= FPSCR_VXSQRT;
            } else if (b == 0.0) {
               cpu->fpscr |= FPSCR_ZX;
            }
            result = wii_fpu_rsqrt_estimate(b);
            break;
         case 28: /* fmsub / fmsubs */
            fpu_flag_snan(cpu, a);
            fpu_flag_snan(cpu, b);
            fpu_flag_snan(cpu, c);
            result = product - b;
            overflow_operands = isfinite(a) && isfinite(b) && isfinite(c);
            if (!single) {
               fpu_note_double_fused(cpu, a, c, b, result, true);
            }
            if (isnan(result) && !isnan(a) && !isnan(b) && !isnan(c)) {
               cpu->fpscr |= isnan(product) ? FPSCR_VXIMZ : FPSCR_VXISI;
            }
            break;
         case 29: /* fmadd / fmadds */
            fpu_flag_snan(cpu, a);
            fpu_flag_snan(cpu, b);
            fpu_flag_snan(cpu, c);
            result = product + b;
            overflow_operands = isfinite(a) && isfinite(b) && isfinite(c);
            if (!single) {
               fpu_note_double_fused(cpu, a, c, b, result, false);
            }
            if (isnan(result) && !isnan(a) && !isnan(b) && !isnan(c)) {
               cpu->fpscr |= isnan(product) ? FPSCR_VXIMZ : FPSCR_VXISI;
            }
            break;
         case 30: /* fnmsub / fnmsubs */
            fpu_flag_snan(cpu, a);
            fpu_flag_snan(cpu, b);
            fpu_flag_snan(cpu, c);
            result = -(product - b);
            overflow_operands = isfinite(a) && isfinite(b) && isfinite(c);
            if (!single) {
               fpu_note_double_fused(cpu, a, c, b, result, true);
            }
            if (isnan(result) && !isnan(a) && !isnan(b) && !isnan(c)) {
               cpu->fpscr |= isnan(product) ? FPSCR_VXIMZ : FPSCR_VXISI;
            }
            break;
         case 31: /* fnmadd / fnmadds */
            fpu_flag_snan(cpu, a);
            fpu_flag_snan(cpu, b);
            fpu_flag_snan(cpu, c);
            result = -(product + b);
            overflow_operands = isfinite(a) && isfinite(b) && isfinite(c);
            if (!single) {
               fpu_note_double_fused(cpu, a, c, b, result, false);
            }
            if (isnan(result) && !isnan(a) && !isnan(b) && !isnan(c)) {
               cpu->fpscr |= isnan(product) ? FPSCR_VXIMZ : FPSCR_VXISI;
            }
            break;
         }

         if (!single && overflow_operands && isinf(result)) {
            cpu->fpscr |= FPSCR_OX | FPSCR_XX;
         }
         fpu_set_result(cpu, frd, result, single);
         if (opcode == 59) {
            /* A single-precision result goes to both paired-single slots;
             * frsqrte (opcode 63) leaves ps1 alone. */
            cpu->ps1[frd] = cpu->fpr[frd];
         }
         break;
      }

      switch (xo) {
      case 0:    /* fcmpu */
      case 32: { /* fcmpo */
         const double a = cpu->fpr[fra];
         const double b = cpu->fpr[frc];
         const uint32_t value = isnan(a) || isnan(b) ? 1u
                              : a < b ? 8u : a > b ? 4u : 2u;
         fpu_flag_snan(cpu, a);
         fpu_flag_snan(cpu, b);
         if (value == 1u && xo == 32) {
            /* An ordered comparison with a NaN is invalid. VXVC is raised
             * for a signalling one too: VE is never enabled in this model. */
            cpu->fpscr |= FPSCR_VXVC;
         }
         cr_set_field(cpu, (instruction >> 23) & 7u, value);
         cpu->fpscr = (cpu->fpscr & ~FPSCR_FPCC_MASK) | (value << 12);
         fpu_update_summary(cpu);
         break;
      }
      case 12: /* frsp */
         fpu_flag_snan(cpu, cpu->fpr[frc]);
         fpu_set_result(cpu, frd, cpu->fpr[frc], true);
         cpu->ps1[frd] = cpu->fpr[frd]; /* a single: both slots */
         break;
      case 14: /* fctiw */
         fpu_set_integer_result(cpu, frd,
                                fpu_round_to_i32(cpu, cpu->fpr[frc], false));
         break;
      case 15: /* fctiwz */
         fpu_set_integer_result(cpu, frd,
                                fpu_round_to_i32(cpu, cpu->fpr[frc], true));
         break;
      case 38: /* mtfsb1 */
      case 70: { /* mtfsb0 */
         const unsigned bit = (instruction >> 21) & 0x1Fu;
         const uint32_t mask = 1u << (31u - bit);
         if (xo == 38) {
            cpu->fpscr |= mask;
         } else {
            cpu->fpscr &= ~mask;
         }
         fpu_update_summary(cpu);
         break;
      }
      case 40: /* fneg */
         cpu->fpr[frd] = -cpu->fpr[frc];
         break;
      case 64: { /* mcrfs */
         const unsigned crfd = (instruction >> 23) & 7u;
         const unsigned crfs = (instruction >> 18) & 7u;
         const unsigned shift = 28u - crfs * 4u;
         const uint32_t value = (cpu->fpscr >> shift) & 0xFu;
         cr_set_field(cpu, crfd, value);
         cpu->fpscr &= ~(0xFu << shift);
         fpu_update_summary(cpu);
         break;
      }
      case 72: /* fmr */
         cpu->fpr[frd] = cpu->fpr[frc];
         break;
      case 136: /* fnabs */
         cpu->fpr[frd] = -fabs(cpu->fpr[frc]);
         break;
      case 264: /* fabs */
         cpu->fpr[frd] = fabs(cpu->fpr[frc]);
         break;
      case 134: { /* mtfsfi */
         const unsigned shift = 28u - ((instruction >> 23) & 7u) * 4u;
         cpu->fpscr = (cpu->fpscr & ~(0xFu << shift)) |
                      (((instruction >> 12) & 0xFu) << shift);
         fpu_update_summary(cpu);
         break;
      }
      case 583: { /* mffs */
         /* mffs transfers raw FPSCR bits into the low word; it is not a
          * floating-point numeric conversion. The high word is zero. */
         const uint64_t raw = cpu->fpscr;
         memcpy(&cpu->fpr[frd], &raw, sizeof(raw));
         break;
      }
      case 711: { /* mtfsf */
         uint64_t raw = 0;
         memcpy(&raw, &cpu->fpr[frc], sizeof(raw));
         const uint32_t value = (uint32_t) raw;
         const unsigned field_mask = (instruction >> 17) & 0xFFu;
         for (unsigned field = 0; field < 8; field++) {
            if (field_mask & (0x80u >> field)) {
               const unsigned shift = 28u - field * 4u;
               const uint32_t mask = 0xFu << shift;
               cpu->fpscr = (cpu->fpscr & ~mask) | (value & mask);
            }
         }
         fpu_update_summary(cpu);
         break;
      }
      default:
         return unsupported(cpu);
      }
      break;
   }

   case 18: { /* b / bl */
      const uint32_t li = sign_extend26(instruction);
      const bool absolute = (instruction & 2u) != 0;
      const bool link = (instruction & 1u) != 0;
      if (link) {
         cpu->lr = next_pc;
      }
      if (instruction == 0x48000000u && cpu->idle && cpu->guest_mode &&
          (cpu->msr & WII_MSR_EE) && !cpu->dec_pending) {
         idle_skip(cpu);
      }
      cpu->pc = (absolute ? 0u : cpu->pc) + li;
      return cpu->halt;
   }

   case 16: { /* bc */
      const unsigned bo = (instruction >> 21) & 0x1F;
      const unsigned bi = (instruction >> 16) & 0x1F;
      const uint32_t bd = sign_extend16(instruction & 0xFFFCu);
      const bool absolute = (instruction & 2u) != 0;
      const bool link = (instruction & 1u) != 0;
      bool taken;

      if (!branch_condition(cpu, bo, bi, &taken)) {
         return unsupported(cpu);
      }
      if (link) {
         cpu->lr = next_pc;
      }
      if (taken) {
         next_pc = (absolute ? 0u : cpu->pc) + bd;
         /* Going round a polling idle loop again: skip like `b .`. */
         if (bd == 0xFFFFFFF8u && !absolute && !link && cpu->idle && cpu->guest_mode &&
             (cpu->msr & WII_MSR_EE) && !cpu->dec_pending) {
            uint32_t loop[3] = {0, 0, instruction};
            if (fetch_instruction(cpu, cpu->pc - 8u, &loop[0]) &&
                fetch_instruction(cpu, cpu->pc - 4u, &loop[1]) && wii_cpu_idle_poll_loop(loop)) {
               const unsigned ra = (loop[0] >> 16) & 31u;
               const uint32_t address =
                  (ra ? cpu->gpr[ra] : 0u) + sign_extend16(loop[0] & 0xFFFFu);
               if (idle_poll_address_is_ram(address)) {
                  idle_skip(cpu);
               }
            }
         }
      }
      break;
   }

   case 17: /* sc */
      if (cpu->guest_mode && (!cpu->sc_halts || (cpu->sc_exit_only && !sc_is_exit(cpu)))) {
         enter_exception(cpu, VECTOR_SYSCALL, next_pc, cpu->msr);
         return cpu->halt;
      }
      cpu->pc = next_pc;
      cpu->halt = WII_HALT_SC;
      return cpu->halt;

   case 19: { /* bclr / bcctr / mfcr / mtcrf */
      const unsigned xo = (instruction >> 1) & 0x3FFu;
      if (xo == 33 || xo == 129 || xo == 193 || xo == 225 ||
          xo == 257 || xo == 289 || xo == 417 || xo == 449) {
         /* crnor/crandc/crxor/crnand/crand/creqv/corc/cror */
         const unsigned crb_d = (instruction >> 21) & 0x1Fu;
         const unsigned crb_a = (instruction >> 16) & 0x1Fu;
         const unsigned crb_b = (instruction >> 11) & 0x1Fu;
         const unsigned a = (unsigned) cr_get(cpu, crb_a);
         const unsigned b = (unsigned) cr_get(cpu, crb_b);
         unsigned result;
         switch (xo) {
         case 33:  result = !(a | b); break;
         case 129: result = a & !b; break;
         case 193: result = a ^ b; break;
         case 225: result = !(a & b); break;
         case 257: result = a & b; break;
         case 289: result = !(a ^ b); break;
         case 417: result = a | !b; break;
         default:  result = a | b; break;
         }
         cr_set_bit(cpu, crb_d, result != 0);
         break;
      }
      if (xo == 0) { /* mcrf: copy CR field crfS to crfD */
         const unsigned crf_d = (instruction >> 23) & 7u;
         const unsigned crf_s = (instruction >> 18) & 7u;
         const uint32_t field = (cpu->cr >> (28u - crf_s * 4u)) & 0xFu;
         const unsigned shift = 28u - crf_d * 4u;
         cpu->cr = (cpu->cr & ~(0xFu << shift)) | (field << shift);
         break;
      }
      if (xo == 16 || xo == 528) { /* bclr / bcctr */
         const unsigned bo = (instruction >> 21) & 0x1F;
         const unsigned bi = (instruction >> 16) & 0x1F;
         const bool link = (instruction & 1u) != 0;
         bool taken;

         if (!branch_condition(cpu, bo, bi, &taken)) {
            return unsupported(cpu);
         }
         const uint32_t target = (xo == 16) ? cpu->lr : cpu->ctr;
         if (link) {
            cpu->lr = next_pc;
         }
         if (taken) {
            next_pc = target & ~3u;
         }
         break;
      }
      if (xo == 19) { /* mfcr */
         cpu->gpr[rd] = cpu->cr;
         break;
      }
      if (xo == 33 || xo == 129 || xo == 193 || xo == 225 ||
          xo == 257 || xo == 289 || xo == 417 || xo == 449) {
         break;
      }
      if (xo == 150) { /* isync */
         break;
      }
      if (xo == 50) { /* rfi */
         cpu->pc = cpu->srr0;
         cpu->msr = cpu->srr1;
         cpu->in_irq = false;
         return cpu->halt;
      }
      return unsupported(cpu);
   }

   case 20: { /* rlwimi */
      const unsigned sh = (instruction >> 11) & 0x1F;
      const unsigned mb = (instruction >> 6) & 0x1F;
      const unsigned me = (instruction >> 1) & 0x1F;
      const uint32_t mask = mask_mb_me(mb, me);
      const uint32_t rotated = rotate_left(cpu->gpr[rd], sh);
      cpu->gpr[ra] = (cpu->gpr[ra] & ~mask) | (rotated & mask);
      if (instruction & 1u) {
         cr_set0(cpu, cpu->gpr[ra]);
      }
      break;
   }

   case 21: { /* rlwinm */
      const unsigned sh = (instruction >> 11) & 0x1F;
      const unsigned mb = (instruction >> 6) & 0x1F;
      const unsigned me = (instruction >> 1) & 0x1F;
      const uint32_t mask = mask_mb_me(mb, me);
      uint32_t value = rotate_left(cpu->gpr[rd], sh) & mask;
      if (instruction & 1u) {
         cr_set0(cpu, value);
      }
      cpu->gpr[ra] = value;
      break;
   }

   case 23: { /* rlwnm */
      const unsigned mb = (instruction >> 6) & 0x1F;
      const unsigned me = (instruction >> 1) & 0x1F;
      const uint32_t mask = mask_mb_me(mb, me);
      uint32_t value = rotate_left(cpu->gpr[rd], cpu->gpr[rb]) & mask;
      if (instruction & 1u) {
         cr_set0(cpu, value);
      }
      cpu->gpr[ra] = value;
      break;
   }

   case 31: { /* extended opcodes */
      const unsigned xo = (instruction >> 1) & 0x3FFu;
      switch (xo) {
      case 0: { /* cmp */
         const unsigned crfd = (instruction >> 23) & 7;
         const int32_t a = (int32_t) cpu->gpr[ra];
         const int32_t b = (int32_t) cpu->gpr[rb];
         cr_set_field(cpu, crfd,
                      ((a < b) ? 8u : 0u) | ((a > b) ? 4u : 0u) |
                      ((a == b) ? 2u : 0u) | ((cpu->xer >> 31) & 1u));
         break;
      }
      case 20: { /* lwarx */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         uint32_t value;
         if (!cpu_mem_read(cpu, address, 4, &value)) {
            return cpu->halt;
         }
         cpu->gpr[rd] = value;
         cpu->reservation = true;
         cpu->reservation_address = address;
         break;
      }
      case 150: { /* stwcx. */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         const bool stored = cpu->reservation && cpu->reservation_address == address;
         cpu->reservation = false;
         if (stored && !cpu_mem_write(cpu, address, 4, cpu->gpr[rd])) {
            return cpu->halt;
         }
         cr_set_field(cpu, 0, (stored ? 0x2u : 0u) | ((cpu->xer >> 31) & 1u));
         break;
      }
      case 19: /* mfcr */
         cpu->gpr[rd] = cpu->cr;
         break;
      case 32: { /* cmpl */
         const unsigned crfd = (instruction >> 23) & 7;
         const uint32_t a = cpu->gpr[ra];
         const uint32_t b = cpu->gpr[rb];
         cr_set_field(cpu, crfd,
                      ((a < b) ? 8u : 0u) | ((a > b) ? 4u : 0u) |
                      ((a == b) ? 2u : 0u) | ((cpu->xer >> 31) & 1u));
         break;
      }
      case 4: /* tw */
         if (trap_condition(rd, cpu->gpr[ra], cpu->gpr[rb])) {
            return take_trap(cpu);
         }
         break;

      case 8: { /* subfc */
         const uint64_t sum = (uint64_t) cpu->gpr[rb] +
                              (uint32_t) ~cpu->gpr[ra] + 1u;
         cpu->gpr[rd] = (uint32_t) sum;
         set_xer_ca(cpu, (sum >> 32) != 0);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[rd]);
         break;
      }
      case 10: { /* addc */
         const uint64_t sum = (uint64_t) cpu->gpr[ra] + cpu->gpr[rb];
         cpu->gpr[rd] = (uint32_t) sum;
         set_xer_ca(cpu, (sum >> 32) != 0);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[rd]);
         break;
      }
      case 138: { /* adde */
         const uint64_t sum = (uint64_t) cpu->gpr[ra] + cpu->gpr[rb] +
                              ((cpu->xer >> 29) & 1u);
         cpu->gpr[rd] = (uint32_t) sum;
         set_xer_ca(cpu, (sum >> 32) != 0);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[rd]);
         break;
      }
      case 40: /* subf */
         cpu->gpr[rd] = cpu->gpr[rb] - cpu->gpr[ra];
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[rd]);
         break;
      case 136: { /* subfe */
         const uint64_t sum = (uint64_t) cpu->gpr[rb] +
                              (uint32_t) ~cpu->gpr[ra] +
                              ((cpu->xer >> 29) & 1u);
         cpu->gpr[rd] = (uint32_t) sum;
         set_xer_ca(cpu, (sum >> 32) != 0);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[rd]);
         break;
      }
      case 104: /* neg */
         cpu->gpr[rd] = 0u - cpu->gpr[ra];
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[rd]);
         break;
      case 235: /* mullw */
         cpu->gpr[rd] = cpu->gpr[ra] * cpu->gpr[rb];
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[rd]);
         break;
      case 11: { /* mulhwu */
         const uint64_t product = (uint64_t) cpu->gpr[ra] * cpu->gpr[rb];
         cpu->gpr[rd] = (uint32_t) (product >> 32);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[rd]);
         break;
      }
      case 75: { /* mulhw */
         const int64_t product = (int64_t) (int32_t) cpu->gpr[ra] *
                                 (int32_t) cpu->gpr[rb];
         cpu->gpr[rd] = (uint32_t) ((uint64_t) product >> 32);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[rd]);
         break;
      }
      case 26: { /* cntlzw */
         uint32_t value = cpu->gpr[rd];
         uint32_t count = 0;
         while (count < 32u && !(value & 0x80000000u)) {
            value <<= 1;
            count++;
         }
         cpu->gpr[ra] = count;
         if (instruction & 1u) cr_set0(cpu, count);
         break;
      }
      case 23: { /* lwzx */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         uint32_t value;
         if (!cpu_mem_read(cpu, address, 4, &value)) {
            return cpu->halt;
         }
         cpu->gpr[rd] = value;
         break;
      }
      case 87: { /* lbzx */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         uint32_t value;
         if (!cpu_mem_read(cpu, address, 1, &value)) {
            return cpu->halt;
         }
         cpu->gpr[rd] = value;
         break;
      }
      case 279: { /* lhzx */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         uint32_t value;
         if (!cpu_mem_read(cpu, address, 2, &value)) {
            return cpu->halt;
         }
         cpu->gpr[rd] = value;
         break;
      }
      case 343: { /* lhax */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         uint32_t value;
         if (!cpu_mem_read(cpu, address, 2, &value)) {
            return cpu->halt;
         }
         cpu->gpr[rd] = (uint32_t) (int32_t) (int16_t) value;
         break;
      }
      case 183: { /* stwux: store and update the base register */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         if (!cpu_mem_write(cpu, address, 4, cpu->gpr[rd])) {
            return cpu->halt;
         }
         if (ra != 0) {
            cpu->gpr[ra] = address;
         }
         break;
      }
      case 55: { /* lwzux: load and update the base register */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         uint32_t value;
         if (!cpu_mem_read(cpu, address, 4, &value)) {
            return cpu->halt;
         }
         cpu->gpr[rd] = value;
         if (ra != 0) {
            cpu->gpr[ra] = address;
         }
         break;
      }
      case 119: { /* lbzux: load and update the base register */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         uint32_t value;
         if (!cpu_mem_read(cpu, address, 1, &value)) {
            return cpu->halt;
         }
         cpu->gpr[rd] = value;
         if (ra != 0) {
            cpu->gpr[ra] = address;
         }
         break;
      }
      case 311: { /* lhzux: load and update the base register */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         uint32_t value;
         if (!cpu_mem_read(cpu, address, 2, &value)) {
            return cpu->halt;
         }
         cpu->gpr[rd] = value;
         if (ra != 0) {
            cpu->gpr[ra] = address;
         }
         break;
      }
      case 375: { /* lhaux: load and update the base register */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         uint32_t value;
         if (!cpu_mem_read(cpu, address, 2, &value)) {
            return cpu->halt;
         }
         cpu->gpr[rd] = (uint32_t) (int32_t) (int16_t) value;
         if (ra != 0) {
            cpu->gpr[ra] = address;
         }
         break;
      }
      case 247: { /* stbux: store and update the base register */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         if (!cpu_mem_write(cpu, address, 1, cpu->gpr[rd])) {
            return cpu->halt;
         }
         if (ra != 0) {
            cpu->gpr[ra] = address;
         }
         break;
      }
      case 439: { /* sthux: store and update the base register */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         if (!cpu_mem_write(cpu, address, 2, cpu->gpr[rd])) {
            return cpu->halt;
         }
         if (ra != 0) {
            cpu->gpr[ra] = address;
         }
         break;
      }
      case 151: { /* stwx */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         if (!cpu_mem_write(cpu, address, 4, cpu->gpr[rd])) {
            return cpu->halt;
         }
         break;
      }
      case 215: { /* stbx */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         if (!cpu_mem_write(cpu, address, 1, cpu->gpr[rd])) {
            return cpu->halt;
         }
         break;
      }
      case 407: { /* sthx */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         if (!cpu_mem_write(cpu, address, 2, cpu->gpr[rd])) {
            return cpu->halt;
         }
         break;
      }
      case 534:   /* lwbrx */
      case 662:   /* stwbrx */
      case 790:   /* lhbrx */
      case 918: { /* sthbrx */
         /* Byte-reversed (little-endian) word and halfword accesses, used by
          * drivers for little-endian hardware such as USB. */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         const bool half = xo == 790 || xo == 918;
         if (xo == 534 || xo == 790) {
            uint32_t value = 0;
            if (!cpu_mem_read(cpu, address, half ? 2 : 4, &value)) {
               return cpu->halt;
            }
            cpu->gpr[rd] = half ? (uint32_t) ((value >> 8) | ((value & 0xFFu) << 8))
                                : byte_swap32(value);
         } else {
            const uint32_t value = cpu->gpr[rd];
            if (!cpu_mem_write(cpu, address, half ? 2 : 4,
                               half ? (((value >> 8) & 0xFFu) | ((value & 0xFFu) << 8))
                                    : byte_swap32(value))) {
               return cpu->halt;
            }
         }
         break;
      }
      case 459: /* divwu */
         /* By zero rD is undefined and nothing traps; give 0. */
         cpu->gpr[rd] = cpu->gpr[rb] ? cpu->gpr[ra] / cpu->gpr[rb] : 0u;
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[rd]);
         break;
      case 491: /* divw */
         /* By zero rD is undefined and nothing traps; give 0, or -1 for a
          * negative dividend (the quotient's sign). */
         if (cpu->gpr[rb] == 0) {
            cpu->gpr[rd] = (cpu->gpr[ra] & 0x80000000u) ? 0xFFFFFFFFu : 0u;
         } else {
            cpu->gpr[rd] = (uint32_t) ((int64_t) (int32_t) cpu->gpr[ra] /
                                       (int32_t) cpu->gpr[rb]);
         }
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[rd]);
         break;
      case 200: /* subfze */
      case 202: /* addze */
      case 232: /* subfme */
      case 234: { /* addme */
         /* rD = (rA) or ~(rA), plus zero or minus one, plus XER[CA]. */
         const uint32_t carry = (cpu->xer >> 29) & 1u;
         const uint32_t a = (xo == 200 || xo == 232) ? ~cpu->gpr[ra] : cpu->gpr[ra];
         const uint32_t b = (xo == 232 || xo == 234) ? ~0u : 0u;
         const uint64_t sum = (uint64_t)a + b + carry;
         const uint32_t result = (uint32_t)sum;

         cpu->gpr[rd] = result;
         set_xer_ca(cpu, (sum >> 32) != 0);
         if (xo & 0x200u) {
            /* Signed overflow: the operands agree in sign but the result
             * does not. */
            if (~(a ^ b) & (a ^ result) & 0x80000000u) {
               cpu->xer |= (1u << 30) | (1u << 31);
            }
         }
         if (instruction & 1u) cr_set0(cpu, result);
         break;
      }
      case 922: /* extsh */
      case 954: { /* extsb */
         /* Sign-extend the low half or low byte to a word. */
         const uint32_t value = cpu->gpr[rd];
         const unsigned bits = (xo == 954) ? 8 : 16;
         uint32_t sign_extended;
         if (bits == 16) {
            sign_extended = (uint32_t)(int32_t)(int16_t)(value & 0xFFFFu);
         } else {
            sign_extended = (uint32_t)(int32_t)(int8_t)(value & 0xFFu);
         }
         cpu->gpr[ra] = sign_extended;
         if (instruction & 1u) cr_set0(cpu, sign_extended);
         break;
      }
      case 266: /* add */
         cpu->gpr[rd] = cpu->gpr[ra] + cpu->gpr[rb];
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[rd]);
         break;
      case 28: /* and */
         cpu->gpr[ra] = cpu->gpr[rd] & cpu->gpr[rb];
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 60: /* andc */
         cpu->gpr[ra] = cpu->gpr[rd] & ~cpu->gpr[rb];
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 444: /* or */
         cpu->gpr[ra] = cpu->gpr[rd] | cpu->gpr[rb];
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 316: /* xor */
         cpu->gpr[ra] = cpu->gpr[rd] ^ cpu->gpr[rb];
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 284: /* eqv */
         cpu->gpr[ra] = ~(cpu->gpr[rd] ^ cpu->gpr[rb]);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 412: /* orc */
         cpu->gpr[ra] = cpu->gpr[rd] | ~cpu->gpr[rb];
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 124: /* nor */
         cpu->gpr[ra] = ~(cpu->gpr[rd] | cpu->gpr[rb]);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 476: /* nand */
         cpu->gpr[ra] = ~(cpu->gpr[rd] & cpu->gpr[rb]);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 24: /* slw */
         cpu->gpr[ra] = (cpu->gpr[rb] & 0x20u)
            ? 0u : cpu->gpr[rd] << (cpu->gpr[rb] & 0x1Fu);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 536: /* srw */
         cpu->gpr[ra] = (cpu->gpr[rb] & 0x20u)
            ? 0u : cpu->gpr[rd] >> (cpu->gpr[rb] & 0x1Fu);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 792: /* sraw */
         cpu->gpr[ra] = arithmetic_shift_right(cpu, cpu->gpr[rd],
                                               cpu->gpr[rb] & 0x3Fu);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      case 824: { /* srawi */
         const unsigned sh = (instruction >> 11) & 0x1F;
         cpu->gpr[ra] = arithmetic_shift_right(cpu, cpu->gpr[rd], sh);
         if (instruction & 1u) cr_set0(cpu, cpu->gpr[ra]);
         break;
      }
      case 210: /* mtsr */
         cpu->sr[(instruction >> 16) & 0xFu] = cpu->gpr[rd];
         break;
      case 595: /* mfsr */
         cpu->gpr[rd] = cpu->sr[(instruction >> 16) & 0xFu];
         break;
      case 83: /* mfmsr */
         cpu->gpr[rd] = cpu->msr;
         break;
      case 146: /* mtmsr */
         /* POW naps until an interrupt, and waking clears it. */
         cpu->msr = cpu->gpr[rd] & ~WII_MSR_POW;
         if ((cpu->gpr[rd] & WII_MSR_POW) && cpu->idle && cpu->guest_mode &&
             (cpu->msr & WII_MSR_EE) && !cpu->dec_pending &&
             !(cpu->irq && wii_irq_pending(cpu->irq))) {
            idle_skip(cpu);
         }
         break;
      case 144: { /* mtcrf */
         const uint32_t mask = (instruction >> 12) & 0xFFu;
         for (unsigned field = 0; field < 8; field++) {
            if (mask & (0x80u >> field)) {
               cr_set_field(cpu, field,
                            (cpu->gpr[rd] >> (28u - field * 4u)) & 0xFu);
            }
         }
         break;
      }
      case 371: { /* mftb */
         unsigned tbr = ((instruction >> 11) & 0x1F) << 5;
         tbr |= (instruction >> 16) & 0x1F;
         if (tbr == 268) {
            cpu->gpr[rd] = (uint32_t) cpu->tb;
         } else if (tbr == 269) {
            cpu->gpr[rd] = (uint32_t) (cpu->tb >> 32);
         } else {
            return unsupported(cpu);
         }
         break;
      }
      case 339: { /* mfspr */
         unsigned spr = ((instruction >> 11) & 0x1F) << 5;
         uint32_t *slot;
         spr |= (instruction >> 16) & 0x1F;
         if (spr == 1u) { /* XER */
            cpu->gpr[rd] = cpu->xer;
         } else if (spr == SPR_LR) {
            cpu->gpr[rd] = cpu->lr;
         } else if (spr == SPR_CTR) {
            cpu->gpr[rd] = cpu->ctr;
         } else if (spr == SPR_DSISR) {
            cpu->gpr[rd] = cpu->dsisr;
         } else if (spr == SPR_DAR) {
            cpu->gpr[rd] = cpu->dar;
         } else if (spr == SPR_DEC) {
            cpu->gpr[rd] = cpu->dec;
         } else if (spr == SPR_SRR0) {
            cpu->gpr[rd] = cpu->srr0;
         } else if (spr == SPR_SRR1) {
            cpu->gpr[rd] = cpu->srr1;
         } else if (spr == SPR_TBL) {
            cpu->gpr[rd] = (uint32_t) cpu->tb;
         } else if (spr == SPR_TBU) {
            cpu->gpr[rd] = (uint32_t) (cpu->tb >> 32);
         } else if (spr == SPR_PVR) {
            cpu->gpr[rd] = 0x00083214u;
         } else if (spr >= 272u && spr <= 275u) {
            cpu->gpr[rd] = cpu->sprg[spr - 272u];
         } else if ((slot = high_spr_slot(cpu, spr)) != NULL) {
            cpu->gpr[rd] = *slot;
         } else if ((slot = bat_slot(cpu, spr)) != NULL) {
            cpu->gpr[rd] = *slot;
         } else {
            return unsupported(cpu);
         }
         break;
      }
      case 467: { /* mtspr */
         unsigned spr = ((instruction >> 11) & 0x1F) << 5;
         uint32_t *slot;
         spr |= (instruction >> 16) & 0x1F;
         if (spr == 1u) { /* XER */
            cpu->xer = cpu->gpr[rd];
         } else if (spr == SPR_LR) {
            cpu->lr = cpu->gpr[rd];
         } else if (spr == SPR_CTR) {
            cpu->ctr = cpu->gpr[rd];
         } else if (spr == SPR_DSISR) {
            cpu->dsisr = cpu->gpr[rd];
         } else if (spr == SPR_DAR) {
            cpu->dar = cpu->gpr[rd];
         } else if (spr == SPR_DEC) {
            /* DEC signals when bit 0 goes from 0 to 1. The model counts down
             * to 0 and signals there, so a written 0 (which hardware takes
             * to -1 on the next tick) or a negative value signals now; the
             * SDK writes 0 for an alarm that is already due. */
            const uint32_t value = cpu->gpr[rd];
            const bool fires = value == 0 || (value & 0x80000000u);
            cpu->dec = fires ? 0u : value;
            cpu->dec_pending = fires;
         } else if (spr == SPR_TBL_WRITE) {
            cpu->tb = (cpu->tb & 0xFFFFFFFF00000000ULL) | cpu->gpr[rd];
         } else if (spr == SPR_TBU_WRITE) {
            cpu->tb = (cpu->tb & 0xFFFFFFFFu) | ((uint64_t) cpu->gpr[rd] << 32);
         } else if (spr == SPR_SRR0) {
            cpu->srr0 = cpu->gpr[rd];
         } else if (spr == SPR_SRR1) {
            cpu->srr1 = cpu->gpr[rd];
         } else if (spr >= 272u && spr <= 275u) {
            cpu->sprg[spr - 272u] = cpu->gpr[rd];
         } else if ((slot = high_spr_slot(cpu, spr)) != NULL) {
            *slot = cpu->gpr[rd];
            if (spr == SPR_HID0 && (*slot & WII_HID0_ICFI)) {
               icache_invalidate_all(&cpu->icache);
               if (cpu->code_map) {
                  wii_code_map_invalidate_all(cpu->code_map);
               }
               *slot &= ~WII_HID0_ICFI;
            } else if (spr == SPR_HID2) {
               cpu->memory->locked_cache_enabled = (*slot & HID2_LCE) != 0;
            } else if (spr == SPR_DMA_L) {
               locked_cache_dma(cpu);
            }
         } else if ((slot = bat_slot(cpu, spr)) != NULL) {
            *slot = cpu->gpr[rd];
         } else {
            return unsupported(cpu);
         }
         break;
      }
      case 982: /* icbi */
         icache_invalidate_line(&cpu->icache,
                                (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]);
         if (cpu->code_map) {
            wii_code_map_invalidate(cpu->code_map,
                                    (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]);
         }
         break;
      case 54:   /* dcbst */
      case 86:   /* dcbf */
         /* Memory is always up to date here, but GX looks for new texels only
          * where the guest flushed some. */
         wii_mem_note_write(cpu->memory, (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb], 1);
         break;
      case 470:  /* dcbi */
      case 278:  /* dcbt */
      case 246:  /* dcbtst */
      case 598:  /* sync */
      case 854:  /* eieio */
         break;
      case 533:   /* lswx */
      case 597:   /* lswi */
      case 661:   /* stswx */
      case 725: { /* stswi */
         /* Move bytes through consecutive GPRs, most significant byte first,
          * wrapping from r31 to r0. The immediate forms take NB from the RB
          * field (zero means 32) and use (RA|0); the indexed forms take the
          * count from XER[25:31] and add RB. libogc uses these to move small
          * structures such as clear colours. */
         const bool immediate = xo == 597 || xo == 725;
         uint32_t address = ra ? cpu->gpr[ra] : 0u;
         unsigned count;
         if (immediate) {
            count = rb ? rb : 32u;
         } else {
            address += cpu->gpr[rb];
            count = cpu->xer & 0x7Fu;
         }
         if (count != 0 &&
             !cpu_move_string(cpu, address, rd, count, xo == 533 || xo == 597)) {
            return cpu->halt;
         }
         break;
      }
      case 1014: { /* dcbz */
         const uint32_t address = ((ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb]) & ~31u;
         for (unsigned offset = 0; offset < 32; offset += 4) {
            if (!cpu_mem_write(cpu, address + offset, 4, 0)) {
               return cpu->halt;
            }
         }
         break;
      }
      case 535: /* lfsx */
      case 567: /* lfsux */
      case 599: /* lfdx */
      case 631: /* lfdux */
      case 663: /* stfsx */
      case 695: /* stfsux */
      case 727: /* stfdx */
      case 759: { /* stfdux */
         /* XO bits 6-8 select the access like opcodes 48-55, bit 5 is update. */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         if (!fp_memory_access(cpu, ((xo - 535u) >> 5), rd, address)) {
            return cpu->halt;
         }
         if (((xo - 535u) & 0x20u) && ra) {
            cpu->gpr[ra] = address;
         }
         break;
      }
      case 983: { /* stfiwx: store the register's low 32 bits without converting */
         const uint32_t address = (ra ? cpu->gpr[ra] : 0u) + cpu->gpr[rb];
         uint64_t bits = 0;
         memcpy(&bits, &cpu->fpr[rd], sizeof(bits));
         if (!cpu_mem_write(cpu, address, 4, (uint32_t)bits)) {
            return cpu->halt;
         }
         break;
      }
      default:
         return unsupported(cpu);
      }
      break;
   }

   default:
      return unsupported(cpu);
   }

   if (fpu_check_enabled_exception(cpu, fpscr_before)) {
      return cpu->halt;
   }

   cpu->pc = next_pc;
   return cpu->halt;
}

wii_halt_reason
wii_cpu_run(wii_cpu *cpu, uint64_t max_steps)
{
   uint64_t executed = 0;

   while (cpu->halt == WII_HALT_NONE) {
      if (executed >= max_steps) {
         cpu->halt = WII_HALT_STEP_LIMIT;
         break;
      }
      wii_cpu_step(cpu);
      executed++;
   }
   return cpu->halt;
}

const char *
wii_halt_reason_name(wii_halt_reason reason)
{
   switch (reason) {
   case WII_HALT_NONE:
      return "running";
   case WII_HALT_SC:
      return "sc";
   case WII_HALT_TRAP:
      return "trap";
   case WII_HALT_UNIMPLEMENTED:
      return "unimplemented";
   case WII_HALT_MEMORY_FAULT:
      return "memory-fault";
   case WII_HALT_STEP_LIMIT:
      return "step-limit";
   case WII_HALT_INVALID_INSTRUCTION:
      return "invalid-instruction";
   }
   return "unknown";
}
