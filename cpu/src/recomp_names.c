/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file recomp_names.c
 * @brief Operation keys and mnemonics for recompiler reports.
 *
 * The recompiler counts which instructions it runs natively and which it
 * hands to the interpreter. These tables turn an instruction word into a
 * key for counting and a mnemonic for the report. They follow the
 * interpreter's decoding: opcode 4 matches its full ten-bit extended
 * opcodes first and the five-bit A-form opcodes after, as `wii_cpu_execute`
 * does.
 */

#include "wii/recomp.h"

#include <stddef.h>

/** @brief Opcode-4 extended opcodes the interpreter matches on all ten bits. */
static bool
ps_full_xo(unsigned xo)
{
   switch (xo) {
   case 0: case 6: case 7: case 32: case 38: case 39: case 40: case 64:
   case 72: case 96: case 136: case 264: case 528: case 560: case 592:
   case 624: case 1014:
      return true;
   default:
      return false;
   }
}

/** @brief True when opcode 63's extended opcode is an A-form (five bits). */
static bool
fp63_a_form(uint32_t instruction)
{
   const unsigned xo5 = (instruction >> 1) & 0x1Fu;
   return xo5 >= 18u && xo5 != 19u && xo5 != 27u;
}

uint32_t
wii_recomp_op_key(uint32_t instruction)
{
   const unsigned opcode = instruction >> 26;
   const unsigned xo10 = (instruction >> 1) & 0x3FFu;
   const unsigned xo5 = (instruction >> 1) & 0x1Fu;
   const unsigned rc = instruction & 1u;
   unsigned xo = 0;

   switch (opcode) {
   case 4:
      xo = ps_full_xo(xo10) ? xo10 : (0x400u | xo5);
      break;
   case 19:
   case 31:
      xo = xo10;
      break;
   case 59:
      xo = xo5;
      break;
   case 63:
      xo = fp63_a_form(instruction) ? (0x400u | xo5) : xo10;
      break;
   default:
      /* D-form: the record bit is part of the displacement. */
      return opcode << 16;
   }
   return (opcode << 16) | (xo << 1) | rc;
}

/** @brief Opcode-4 mnemonics. */
static const char *
name_opcode4(uint32_t instruction)
{
   const unsigned xo10 = (instruction >> 1) & 0x3FFu;

   if (ps_full_xo(xo10)) {
      switch (xo10) {
      case 0: return "ps_cmpu0";
      case 6: return "psq_lx";
      case 7: return "psq_stx";
      case 32: return "ps_cmpo0";
      case 38: return "psq_lux";
      case 39: return "psq_stux";
      case 40: return "ps_neg";
      case 64: return "ps_cmpu1";
      case 72: return "ps_mr";
      case 96: return "ps_cmpo1";
      case 136: return "ps_nabs";
      case 264: return "ps_abs";
      case 528: return "ps_merge00";
      case 560: return "ps_merge01";
      case 592: return "ps_merge10";
      case 624: return "ps_merge11";
      default: return "dcbz_l";
      }
   }
   switch ((instruction >> 1) & 0x1Fu) {
   case 10: return "ps_sum0";
   case 11: return "ps_sum1";
   case 12: return "ps_muls0";
   case 13: return "ps_muls1";
   case 14: return "ps_madds0";
   case 15: return "ps_madds1";
   case 18: return "ps_div";
   case 20: return "ps_sub";
   case 21: return "ps_add";
   case 23: return "ps_sel";
   case 24: return "ps_res";
   case 25: return "ps_mul";
   case 26: return "ps_rsqrte";
   case 28: return "ps_msub";
   case 29: return "ps_madd";
   case 30: return "ps_nmsub";
   case 31: return "ps_nmadd";
   default: return "?";
   }
}

/** @brief Opcode-19 mnemonics. */
static const char *
name_opcode19(uint32_t instruction)
{
   switch ((instruction >> 1) & 0x3FFu) {
   case 0: return "mcrf";
   case 16: return (instruction & 1u) ? "bclrl" : "bclr";
   case 33: return "crnor";
   case 50: return "rfi";
   case 129: return "crandc";
   case 150: return "isync";
   case 193: return "crxor";
   case 225: return "crnand";
   case 257: return "crand";
   case 289: return "creqv";
   case 417: return "crorc";
   case 449: return "cror";
   case 528: return (instruction & 1u) ? "bcctrl" : "bcctr";
   default: return "?";
   }
}

/** @brief Opcode-31 mnemonics without the record dot. */
static const char *
name_opcode31(unsigned xo)
{
   switch (xo) {
   case 0: return "cmp";
   case 4: return "tw";
   case 8: return "subfc";
   case 10: return "addc";
   case 11: return "mulhwu";
   case 19: return "mfcr";
   case 20: return "lwarx";
   case 23: return "lwzx";
   case 24: return "slw";
   case 26: return "cntlzw";
   case 28: return "and";
   case 32: return "cmpl";
   case 40: return "subf";
   case 54: return "dcbst";
   case 55: return "lwzux";
   case 60: return "andc";
   case 75: return "mulhw";
   case 83: return "mfmsr";
   case 86: return "dcbf";
   case 87: return "lbzx";
   case 104: return "neg";
   case 119: return "lbzux";
   case 124: return "nor";
   case 136: return "subfe";
   case 138: return "adde";
   case 144: return "mtcrf";
   case 146: return "mtmsr";
   case 150: return "stwcx.";
   case 151: return "stwx";
   case 183: return "stwux";
   case 200: return "subfze";
   case 202: return "addze";
   case 210: return "mtsr";
   case 215: return "stbx";
   case 232: return "subfme";
   case 234: return "addme";
   case 235: return "mullw";
   case 246: return "dcbtst";
   case 247: return "stbux";
   case 266: return "add";
   case 278: return "dcbt";
   case 279: return "lhzx";
   case 284: return "eqv";
   case 311: return "lhzux";
   case 316: return "xor";
   case 339: return "mfspr";
   case 343: return "lhax";
   case 371: return "mftb";
   case 375: return "lhaux";
   case 407: return "sthx";
   case 412: return "orc";
   case 439: return "sthux";
   case 444: return "or";
   case 459: return "divwu";
   case 467: return "mtspr";
   case 470: return "dcbi";
   case 476: return "nand";
   case 491: return "divw";
   case 533: return "lswx";
   case 534: return "lwbrx";
   case 535: return "lfsx";
   case 536: return "srw";
   case 567: return "lfsux";
   case 595: return "mfsr";
   case 597: return "lswi";
   case 598: return "sync";
   case 599: return "lfdx";
   case 631: return "lfdux";
   case 661: return "stswx";
   case 662: return "stwbrx";
   case 663: return "stfsx";
   case 695: return "stfsux";
   case 725: return "stswi";
   case 727: return "stfdx";
   case 759: return "stfdux";
   case 790: return "lhbrx";
   case 792: return "sraw";
   case 824: return "srawi";
   case 854: return "eieio";
   case 918: return "sthbrx";
   case 922: return "extsh";
   case 954: return "extsb";
   case 982: return "icbi";
   case 983: return "stfiwx";
   case 1014: return "dcbz";
   default: return "?";
   }
}

/** @brief Opcode-31 mnemonics with the record dot where Rc is set. */
static const char *
name_opcode31_rc(uint32_t instruction)
{
   /* Only the integer ALU forms have a record variant worth naming. */
   static const struct { unsigned xo; const char *dot; } dotted[] = {
      { 8, "subfc." },   { 10, "addc." },   { 11, "mulhwu." },
      { 24, "slw." },    { 26, "cntlzw." }, { 28, "and." },
      { 40, "subf." },   { 60, "andc." },   { 75, "mulhw." },
      { 104, "neg." },   { 124, "nor." },   { 136, "subfe." },
      { 138, "adde." },  { 200, "subfze." }, { 202, "addze." },
      { 232, "subfme." }, { 234, "addme." }, { 235, "mullw." },
      { 266, "add." },   { 284, "eqv." },   { 316, "xor." },
      { 412, "orc." },   { 444, "or." },    { 459, "divwu." },
      { 476, "nand." },  { 491, "divw." },  { 536, "srw." },
      { 792, "sraw." },  { 824, "srawi." }, { 922, "extsh." },
      { 954, "extsb." },
   };
   const unsigned xo = (instruction >> 1) & 0x3FFu;

   if ((instruction & 1u) != 0) {
      for (size_t i = 0; i < sizeof(dotted) / sizeof(dotted[0]); i++) {
         if (dotted[i].xo == xo) {
            return dotted[i].dot;
         }
      }
   }
   return name_opcode31(xo);
}

/** @brief Opcode-59 (single-precision) mnemonics. */
static const char *
name_opcode59(uint32_t instruction)
{
   switch ((instruction >> 1) & 0x1Fu) {
   case 18: return "fdivs";
   case 20: return "fsubs";
   case 21: return "fadds";
   case 22: return "fsqrts";
   case 24: return "fres";
   case 25: return "fmuls";
   case 28: return "fmsubs";
   case 29: return "fmadds";
   case 30: return "fnmsubs";
   case 31: return "fnmadds";
   default: return "?";
   }
}

/** @brief Opcode-63 (double-precision and FPSCR) mnemonics. */
static const char *
name_opcode63(uint32_t instruction)
{
   if (fp63_a_form(instruction)) {
      switch ((instruction >> 1) & 0x1Fu) {
      case 18: return "fdiv";
      case 20: return "fsub";
      case 21: return "fadd";
      case 22: return "fsqrt";
      case 23: return "fsel";
      case 24: return "fres";
      case 25: return "fmul";
      case 26: return "frsqrte";
      case 28: return "fmsub";
      case 29: return "fmadd";
      case 30: return "fnmsub";
      case 31: return "fnmadd";
      default: return "?";
      }
   }
   switch ((instruction >> 1) & 0x3FFu) {
   case 0: return "fcmpu";
   case 12: return "frsp";
   case 14: return "fctiw";
   case 15: return "fctiwz";
   case 32: return "fcmpo";
   case 38: return "mtfsb1";
   case 40: return "fneg";
   case 64: return "mcrfs";
   case 70: return "mtfsb0";
   case 72: return "fmr";
   case 134: return "mtfsfi";
   case 136: return "fnabs";
   case 264: return "fabs";
   case 583: return "mffs";
   case 711: return "mtfsf";
   default: return "?";
   }
}

const char *
wii_recomp_name(uint32_t instruction)
{
   static const char *const d_form[64] = {
      [3] = "twi",      [7] = "mulli",    [8] = "subfic",   [10] = "cmpli",
      [11] = "cmpi",    [12] = "addic",   [13] = "addic.",  [14] = "addi",
      [15] = "addis",   [16] = "bc",      [17] = "sc",      [18] = "b",
      [20] = "rlwimi",  [21] = "rlwinm",  [23] = "rlwnm",   [24] = "ori",
      [25] = "oris",    [26] = "xori",    [27] = "xoris",   [28] = "andi.",
      [29] = "andis.",  [32] = "lwz",     [33] = "lwzu",    [34] = "lbz",
      [35] = "lbzu",    [36] = "stw",     [37] = "stwu",    [38] = "stb",
      [39] = "stbu",    [40] = "lhz",     [41] = "lhzu",    [42] = "lha",
      [43] = "lhau",    [44] = "sth",     [45] = "sthu",    [46] = "lmw",
      [47] = "stmw",    [48] = "lfs",     [49] = "lfsu",    [50] = "lfd",
      [51] = "lfdu",    [52] = "stfs",    [53] = "stfsu",   [54] = "stfd",
      [55] = "stfdu",   [56] = "psq_l",   [57] = "psq_lu",  [60] = "psq_st",
      [61] = "psq_stu",
   };
   const unsigned opcode = instruction >> 26;

   switch (opcode) {
   case 4:
      return name_opcode4(instruction);
   case 19:
      return name_opcode19(instruction);
   case 20:
   case 21:
   case 23:
      if ((instruction & 1u) != 0) {
         return opcode == 20 ? "rlwimi." : (opcode == 21 ? "rlwinm." : "rlwnm.");
      }
      return d_form[opcode];
   case 31:
      return name_opcode31_rc(instruction);
   case 59:
      return name_opcode59(instruction);
   case 63:
      return name_opcode63(instruction);
   default:
      return d_form[opcode] ? d_form[opcode] : "?";
   }
}
