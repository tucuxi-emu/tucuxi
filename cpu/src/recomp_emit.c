/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file recomp_emit.c
 * @brief Emit Espresso code for integer basic blocks.
 *
 * Stage (c) of ADR 0009. Guest GPRs live in the wii_cpu context; host r31
 * points at the context. Each guest operation loads its sources into host r3
 * and r4, computes into r0 and stores the result. The generated function never
 * calls a helper, so the guest state is complete when it returns.
 */

#include "wii/recomp_emit.h"

#include <stddef.h>

/** @brief Encode a D-form instruction. */
static uint32_t
d_form(unsigned opcode, unsigned rt, unsigned ra, int32_t displacement)
{
   return (opcode << 26) | (rt << 21) | (ra << 16) |
          ((uint32_t) displacement & 0xFFFFu);
}

/** @brief Encode an X-form instruction. */
static uint32_t
x_form(unsigned opcode,
       unsigned rt,
       unsigned ra,
       unsigned rb,
       unsigned xo,
       bool record)
{
   return (opcode << 26) | (rt << 21) | (ra << 16) | (rb << 11) |
          (xo << 1) | (record ? 1u : 0u);
}

/** @brief Encode `mfspr` (xo 339) or `mtspr` (xo 467). */
static uint32_t
spr_form(unsigned opcode, unsigned rt, unsigned spr, unsigned xo)
{
   return (opcode << 26) | (rt << 21) |
          ((spr & 0x1Fu) << 16) | ((spr >> 5) << 11) | (xo << 1);
}

/** @brief Encode `rlwinm`. */
static uint32_t
rlwinm_form(unsigned rs,
            unsigned ra,
            unsigned sh,
            unsigned mb,
            unsigned me,
            bool record)
{
   return (21u << 26) | (rs << 21) | (ra << 16) | (sh << 11) |
          (mb << 6) | (me << 1) | (record ? 1u : 0u);
}

/** @brief Encode `srawi`. */
static uint32_t
srawi_form(unsigned rs, unsigned ra, unsigned sh, bool record)
{
   return (31u << 26) | (rs << 21) | (ra << 16) | (sh << 11) |
          (824u << 1) | (record ? 1u : 0u);
}

/** @brief Encode `cmpw`/`cmplw` (`xo` 0 or 32) against host CR0. */
static uint32_t
cmp_form(unsigned xo, unsigned ra, unsigned rb)
{
   return (31u << 26) | (ra << 16) | (rb << 11) | (xo << 1);
}

/** @brief Encode `cmpwi`/`cmplwi` (`opcode` 11 or 10) against host CR0. */
static uint32_t
cmpi_form(unsigned opcode, unsigned ra, int32_t simm)
{
   return (opcode << 26) | (ra << 16) | ((uint32_t) simm & 0xFFFFu);
}

/** @brief Encode `rlwimi`. */
static uint32_t
rlwimi_form(unsigned rs,
            unsigned ra,
            unsigned sh,
            unsigned mb,
            unsigned me)
{
   return (20u << 26) | (rs << 21) | (ra << 16) | (sh << 11) |
          (mb << 6) | (me << 1);
}

/** @brief Encode `mfcr rD`. */
static uint32_t
mfcr_form(unsigned rt)
{
   return (31u << 26) | (rt << 21) | (19u << 1);
}

/** @brief Byte offset of guest GPR @p reg in ::wii_cpu. */
static int
gpr_offset(unsigned reg)
{
   return (int) (offsetof(wii_cpu, gpr) +
                 sizeof(((wii_cpu *) 0)->gpr[0]) * reg);
}

/** @brief Byte offset of the guest PC in ::wii_cpu. */
static int
pc_offset(void)
{
   return (int) offsetof(wii_cpu, pc);
}

/** @brief Byte offset of the guest LR in ::wii_cpu. */
static int
lr_offset(void)
{
   return (int) offsetof(wii_cpu, lr);
}

/** @brief Byte offset of the guest CR in ::wii_cpu. */
static int
cr_offset(void)
{
   return (int) offsetof(wii_cpu, cr);
}

/** @brief Byte offset of the guest XER in ::wii_cpu. */
static int
xer_offset(void)
{
   return (int) offsetof(wii_cpu, xer);
}

/** @brief Byte offset of the guest CTR in ::wii_cpu. */
static int
ctr_offset(void)
{
   return (int) offsetof(wii_cpu, ctr);
}

static bool
emit_word(wii_recomp_emitter *emitter, uint32_t word)
{
   if (emitter->count >= emitter->capacity) {
      emitter->overflow = true;
      return false;
   }
   emitter->code[emitter->count++] = word;
   return true;
}

static bool
emit_d(wii_recomp_emitter *emitter,
       unsigned opcode,
       unsigned rt,
       unsigned ra,
       int32_t displacement)
{
   return emit_word(emitter, d_form(opcode, rt, ra, displacement));
}

static bool
emit_lwz(wii_recomp_emitter *emitter, unsigned rt, int displacement, unsigned ra)
{
   return emit_d(emitter, 32, rt, ra, displacement);
}

static bool
emit_stw(wii_recomp_emitter *emitter, unsigned rs, int displacement, unsigned ra)
{
   return emit_d(emitter, 36, rs, ra, displacement);
}

static bool
emit_load_gpr(wii_recomp_emitter *emitter, unsigned host, unsigned guest)
{
   return emit_lwz(emitter, host, gpr_offset(guest), 31);
}

static bool
emit_store_gpr(wii_recomp_emitter *emitter, unsigned guest, unsigned host)
{
   return emit_stw(emitter, host, gpr_offset(guest), 31);
}

/** @brief Load a 32-bit constant into @p rt, clobbering no other register. */
static bool
emit_load_constant(wii_recomp_emitter *emitter, unsigned rt, uint32_t value)
{
   return emit_d(emitter, 15, rt, 0, (int32_t) (value >> 16)) &&
          emit_d(emitter, 24, rt, rt, (int32_t) (value & 0xFFFFu));
}

static bool
emit_store_pc(wii_recomp_emitter *emitter, uint32_t pc)
{
   return emit_load_constant(emitter, 0, pc) &&
          emit_stw(emitter, 0, pc_offset(), 31);
}

static bool
emit_store_lr(wii_recomp_emitter *emitter, uint32_t lr)
{
   return emit_load_constant(emitter, 0, lr) &&
          emit_stw(emitter, 0, lr_offset(), 31);
}

/**
 * @brief Insert host CR0 into one guest CR field.
 *
 * Host `cmpw`/`cmplw`/`cmpwi` leave their result in CR0. The guest CR lives in
 * the context, so the field is merged in place; the guest XER supplies the SO
 * bit because the host XER belongs to the C runtime.
 */
static bool
emit_cr_field_from_cr0(wii_recomp_emitter *emitter, unsigned field)
{
   const unsigned shift = (32u - field * 4u) & 31u;
   const unsigned mb = field * 4u;
   const unsigned me = field * 4u + 3u;

   return emit_word(emitter, mfcr_form(0)) &&
          emit_word(emitter, rlwinm_form(0, 0, 0, 0, 2, false)) &&
          emit_lwz(emitter, 4, xer_offset(), 31) &&
          emit_word(emitter, rlwinm_form(4, 4, 29, 3, 3, false)) &&
          emit_word(emitter, x_form(31, 0, 0, 4, 444, false)) &&
          emit_word(emitter, rlwinm_form(0, 0, shift, mb, me, false)) &&
          emit_lwz(emitter, 3, cr_offset(), 31) &&
          emit_word(emitter, rlwimi_form(0, 3, 0, mb, me)) &&
          emit_stw(emitter, 3, cr_offset(), 31);
}

/** @brief Emit a cmp/cmpl/cmpi/cmpli instruction against host CR0. */
static bool
emit_compare(wii_recomp_emitter *emitter,
             uint32_t word,
             bool immediate,
             bool is_unsigned)
{
   const unsigned field = (word >> 23) & 7u;
   const unsigned ra = (word >> 16) & 0x1Fu;

   if ((word & (1u << 21)) != 0) {
      /* L=1 selects a 64-bit compare, which Broadway does not have. */
      return false;
   }

   if (immediate) {
      if (!emit_load_gpr(emitter, 3, ra) ||
          !emit_word(emitter, cmpi_form(is_unsigned ? 10u : 11u, 3,
                                        (int16_t) (word & 0xFFFFu)))) {
         return false;
      }
   } else {
      const unsigned rb = (word >> 11) & 0x1Fu;

      if (!emit_load_gpr(emitter, 3, ra) ||
          !emit_load_gpr(emitter, 4, rb) ||
          !emit_word(emitter, cmp_form(is_unsigned ? 32u : 0u, 3, 4))) {
         return false;
      }
   }

   return emit_cr_field_from_cr0(emitter, field);
}

/** @brief Emit guest `mfcr`. */
static bool
emit_mfcr(wii_recomp_emitter *emitter, uint32_t word)
{
   const unsigned rt = (word >> 21) & 0x1Fu;

   return emit_lwz(emitter, 0, cr_offset(), 31) &&
          emit_store_gpr(emitter, rt, 0);
}

/** @brief Emit guest `mtcrf` for the fields selected by CRM. */
static bool
emit_mtcrf(wii_recomp_emitter *emitter, uint32_t word)
{
   const unsigned crm = (word >> 12) & 0xFFu;
   const unsigned rs = (word >> 21) & 0x1Fu;

   if (!emit_load_gpr(emitter, 3, rs) ||
       !emit_lwz(emitter, 4, cr_offset(), 31)) {
      return false;
   }

   for (unsigned field = 0; field < 8; field++) {
      if ((crm & (0x80u >> field)) != 0) {
         const unsigned mb = field * 4u;
         const unsigned me = field * 4u + 3u;

         if (!emit_word(emitter, rlwimi_form(3, 4, 0, mb, me))) {
            return false;
         }
      }
   }

   return emit_stw(emitter, 4, cr_offset(), 31);
}

/**
 * @brief Evaluate a branch condition into host CR0.
 *
 * CR tests are reduced to zero/nonzero in host CR0; CTR conditions decrement
 * the guest CTR first, as the interpreter does.
 */
static bool
emit_condition(wii_recomp_emitter *emitter, unsigned bo, unsigned bi)
{
   bo &= ~1u;

   if (bo == 12u || bo == 4u) {
      return emit_lwz(emitter, 0, cr_offset(), 31) &&
             emit_word(emitter, rlwinm_form(0, 0, 0, bi, bi, false)) &&
             emit_word(emitter, cmpi_form(11u, 0, 0));
   }
   if (bo == 16u || bo == 18u) {
      return emit_lwz(emitter, 3, ctr_offset(), 31) &&
             emit_d(emitter, 14, 3, 3, -1) &&
             emit_stw(emitter, 3, ctr_offset(), 31) &&
             emit_word(emitter, cmpi_form(11u, 3, 0));
   }
   return false;
}

/** @brief Emit a `bc` with a zero displacement, for later patching. */
static bool
emit_bc_placeholder(wii_recomp_emitter *emitter,
                    unsigned bo,
                    unsigned bi,
                    size_t *index)
{
   *index = emitter->count;
   return emit_word(emitter, (16u << 26) | (bo << 21) | (bi << 16));
}

/** @brief Point a placeholder `bc` at another word in the same block. */
static bool
patch_bc(wii_recomp_emitter *emitter, size_t index, size_t target)
{
   const int32_t displacement = (int32_t) (target - index) * 4;

   if (displacement < -32768 || displacement > 32767) {
      return false;
   }
   emitter->code[index] = (emitter->code[index] & 0xFFFF0003u) |
                          ((uint32_t) displacement & 0xFFFCu);
   return true;
}

/** @brief Emit the exit paths of a conditional branch block. */
static bool
emit_conditional_end(wii_recomp_emitter *emitter,
                     const wii_recomp_block *block,
                     uint32_t last)
{
   const unsigned bo = (last >> 21) & 0x1Fu;
   const unsigned bi = (last >> 16) & 0x1Fu;
   const unsigned condition = bo & ~1u;
   size_t taken_branch;
   size_t skip_branch;
   size_t taken_index;
   size_t done_index;
   bool taken_when_nonzero;

   if ((last & 1u) != 0 && !emit_store_lr(emitter, block->next_pc)) {
      return false;
   }

   if (condition == 20u) {
      return emit_store_pc(emitter, block->target);
   }
   if (!emit_condition(emitter, bo, bi)) {
      return false;
   }

   taken_when_nonzero = condition == 12u || condition == 16u;
   /* bne is BO=4; beq is BO=12. BI=2 selects CR0[EQ]. */
   if (!emit_bc_placeholder(emitter, taken_when_nonzero ? 4u : 12u, 2u,
                            &taken_branch)) {
      return false;
   }
   if (!emit_store_pc(emitter, block->next_pc)) {
      return false;
   }
   if (!emit_bc_placeholder(emitter, 20u, 0u, &skip_branch)) {
      return false;
   }

   taken_index = emitter->count;
   if (!patch_bc(emitter, taken_branch, taken_index)) {
      return false;
   }
   if (!emit_store_pc(emitter, block->target)) {
      return false;
   }
   done_index = emitter->count;
   return patch_bc(emitter, skip_branch, done_index);
}

/** @brief Emit `mr rA,rS` (an `or` with both operands the same). */
static bool
emit_mr(wii_recomp_emitter *emitter, unsigned ra, unsigned rs)
{
   return emit_word(emitter, x_form(31, rs, ra, rs, 444, false));
}

/** @brief Emit `li rD,SIMM`. */
static bool
emit_li(wii_recomp_emitter *emitter, unsigned rt, int32_t value)
{
   return emit_d(emitter, 14, rt, 0, value);
}

/** @brief Call an absolute helper address through CTR. */
static bool
emit_call_absolute(wii_recomp_emitter *emitter, uint32_t address)
{
   return emit_load_constant(emitter, 12, address) &&
          emit_word(emitter, spr_form(31, 12, 9, 467)) &&
          emit_word(emitter, 0x4E800421u);
}

/**
 * @brief Branch to the epilogue when a helper returned false.
 *
 * The branch is patched after the block's normal PC store, so a fault keeps
 * the precise guest PC the helper saw instead of the block exit PC.
 */
static bool
emit_require_success(wii_recomp_emitter *emitter)
{
   size_t index;

   if (emitter->exit_fixup_count >= WII_RECOMP_MAX_BLOCK) {
      return false;
   }
   if (!emit_word(emitter, cmpi_form(11u, 3u, 0)) ||
       !emit_bc_placeholder(emitter, 12u, 2u, &index)) {
      return false;
   }
   emitter->exit_fixups[emitter->exit_fixup_count++] = index;
   return true;
}

/** @brief Compute a D-form address into host r4. */
static bool
emit_address_d(wii_recomp_emitter *emitter, uint32_t word)
{
   const unsigned ra = (word >> 16) & 0x1Fu;
   const int32_t displacement = (int16_t) (word & 0xFFFFu);

   if (ra == 0) {
      return emit_li(emitter, 4, displacement);
   }
   return emit_load_gpr(emitter, 4, ra) &&
          emit_d(emitter, 14, 4, 4, displacement);
}

/** @brief Compute an X-form address (RA or zero plus RB) into host r4. */
static bool
emit_address_x(wii_recomp_emitter *emitter, uint32_t word)
{
   const unsigned ra = (word >> 16) & 0x1Fu;
   const unsigned rb = (word >> 11) & 0x1Fu;

   if (ra == 0) {
      if (!emit_li(emitter, 4, 0)) {
         return false;
      }
   } else if (!emit_load_gpr(emitter, 4, ra)) {
      return false;
   }
   return emit_load_gpr(emitter, 5, rb) &&
          emit_word(emitter, x_form(31, 4, 4, 5, 266, false));
}

/** @brief Emit a load through wii_recomp_load. */
static bool
emit_memory_load(wii_recomp_emitter *emitter,
                 uint32_t word,
                 uint32_t pc,
                 unsigned size,
                 bool sign_extend,
                 bool indexed,
                 bool update,
                 const wii_recomp_ops *ops)
{
   const unsigned rt = (word >> 21) & 0x1Fu;
   const unsigned ra = (word >> 16) & 0x1Fu;

   if (!ops || ops->load == 0) {
      return false;
   }
   if (!emit_store_pc(emitter, pc) ||
       !(indexed ? emit_address_x(emitter, word)
                 : emit_address_d(emitter, word)) ||
       !emit_mr(emitter, 3, 31) ||
       !emit_li(emitter, 5, (int32_t) size) ||
       !emit_li(emitter, 6, sign_extend ? 1 : 0) ||
       !emit_li(emitter, 7, (int32_t) rt) ||
       !emit_call_absolute(emitter, ops->load) ||
       !emit_require_success(emitter)) {
      return false;
   }
   if (update) {
      if (ra == 0) {
         return false;
      }
      if (!(indexed ? emit_address_x(emitter, word)
                    : emit_address_d(emitter, word)) ||
          !emit_store_gpr(emitter, ra, 4)) {
         return false;
      }
   }
   return true;
}

/** @brief Emit a store through wii_recomp_store. */
static bool
emit_memory_store(wii_recomp_emitter *emitter,
                  uint32_t word,
                  uint32_t pc,
                  unsigned size,
                  bool indexed,
                  bool update,
                  const wii_recomp_ops *ops)
{
   const unsigned rt = (word >> 21) & 0x1Fu;
   const unsigned ra = (word >> 16) & 0x1Fu;

   if (!ops || ops->store == 0) {
      return false;
   }
   if (!emit_store_pc(emitter, pc) ||
       !(indexed ? emit_address_x(emitter, word)
                 : emit_address_d(emitter, word)) ||
       !emit_mr(emitter, 3, 31) ||
       !emit_li(emitter, 5, (int32_t) size) ||
       !emit_load_gpr(emitter, 6, rt) ||
       !emit_call_absolute(emitter, ops->store) ||
       !emit_require_success(emitter)) {
      return false;
   }
   if (update) {
      if (ra == 0) {
         return false;
      }
      if (!(indexed ? emit_address_x(emitter, word)
                    : emit_address_d(emitter, word)) ||
          !emit_store_gpr(emitter, ra, 4)) {
         return false;
      }
   }
   return true;
}

/** @brief Emit one of the supported integer memory instructions. */
static bool
emit_memory(wii_recomp_emitter *emitter,
            uint32_t word,
            uint32_t pc,
            const wii_recomp_ops *ops)
{
   const unsigned opcode = word >> 26;
   const unsigned xo = (word >> 1) & 0x3FFu;

   switch (opcode) {
   case 32: /* lwz */
      return emit_memory_load(emitter, word, pc, 4, false, false, false, ops);
   case 33: /* lwzu */
      return emit_memory_load(emitter, word, pc, 4, false, false, true, ops);
   case 34: /* lbz */
      return emit_memory_load(emitter, word, pc, 1, false, false, false, ops);
   case 35: /* lbzu */
      return emit_memory_load(emitter, word, pc, 1, false, false, true, ops);
   case 36: /* stw */
      return emit_memory_store(emitter, word, pc, 4, false, false, ops);
   case 37: /* stwu */
      return emit_memory_store(emitter, word, pc, 4, false, true, ops);
   case 38: /* stb */
      return emit_memory_store(emitter, word, pc, 1, false, false, ops);
   case 39: /* stbu */
      return emit_memory_store(emitter, word, pc, 1, false, true, ops);
   case 40: /* lhz */
      return emit_memory_load(emitter, word, pc, 2, false, false, false, ops);
   case 41: /* lhzu */
      return emit_memory_load(emitter, word, pc, 2, false, false, true, ops);
   case 42: /* lha */
      return emit_memory_load(emitter, word, pc, 2, true, false, false, ops);
   case 43: /* lhau */
      return emit_memory_load(emitter, word, pc, 2, true, false, true, ops);
   case 44: /* sth */
      return emit_memory_store(emitter, word, pc, 2, false, false, ops);
   case 45: /* sthu */
      return emit_memory_store(emitter, word, pc, 2, false, true, ops);
   case 31:
      switch (xo) {
      case 23:  /* lwzx */
         return emit_memory_load(emitter, word, pc, 4, false, true, false, ops);
      case 87:  /* lbzx */
         return emit_memory_load(emitter, word, pc, 1, false, true, false, ops);
      case 151: /* stwx */
         return emit_memory_store(emitter, word, pc, 4, true, false, ops);
      case 183: /* stwux */
         return emit_memory_store(emitter, word, pc, 4, true, true, ops);
      case 215: /* stbx */
         return emit_memory_store(emitter, word, pc, 1, true, false, ops);
      case 279: /* lhzx */
         return emit_memory_load(emitter, word, pc, 2, false, true, false, ops);
      case 343: /* lhax */
         return emit_memory_load(emitter, word, pc, 2, true, true, false, ops);
      case 407: /* sthx */
         return emit_memory_store(emitter, word, pc, 2, true, false, ops);
      default:
         return false;
      }
   default:
      return false;
   }
}

static bool
emit_prologue(wii_recomp_emitter *emitter)
{
   /* stwu r1,-16(r1); mflr r0; stw r0,20(r1); stw r31,12(r1); mr r31,r3 */
   return emit_d(emitter, 37, 1, 1, -16) &&
          emit_word(emitter, spr_form(31, 0, 8, 339)) &&
          emit_stw(emitter, 0, 20, 1) &&
          emit_stw(emitter, 31, 12, 1) &&
          emit_word(emitter, x_form(31, 3, 31, 3, 444, false));
}

static bool
emit_epilogue(wii_recomp_emitter *emitter)
{
   /* lwz r0,20(r1); lwz r31,12(r1); mtlr r0; addi r1,r1,16; blr */
   return emit_lwz(emitter, 0, 20, 1) &&
          emit_lwz(emitter, 31, 12, 1) &&
          emit_word(emitter, spr_form(31, 0, 8, 467)) &&
          emit_d(emitter, 14, 1, 1, 16) &&
          emit_word(emitter, 0x4E800020u);
}

/** @brief Emit an addi/addis family instruction. */
static bool
emit_add_immediate(wii_recomp_emitter *emitter, uint32_t word, unsigned opcode)
{
   const unsigned rd = (word >> 21) & 0x1Fu;
   const unsigned ra = (word >> 16) & 0x1Fu;
   const int32_t simm = (int16_t) (word & 0xFFFFu);

   if (ra == 0) {
      return emit_d(emitter, opcode, 0, 0, simm) &&
             emit_store_gpr(emitter, rd, 0);
   }
   return emit_load_gpr(emitter, 3, ra) &&
          emit_d(emitter, opcode, 0, 3, simm) &&
          emit_store_gpr(emitter, rd, 0);
}

/** @brief Emit a logical-immediate instruction (`ori`, `oris`, `xori`, ...). */
static bool
emit_logical_immediate(wii_recomp_emitter *emitter,
                       uint32_t word,
                       unsigned opcode)
{
   const unsigned rs = (word >> 21) & 0x1Fu;
   const unsigned ra = (word >> 16) & 0x1Fu;

   return emit_load_gpr(emitter, 3, rs) &&
          emit_d(emitter, opcode, 3, 0, (int32_t) (word & 0xFFFFu)) &&
          emit_store_gpr(emitter, ra, 0);
}

/** @brief Emit `mulli`. */
static bool
emit_mulli(wii_recomp_emitter *emitter, uint32_t word)
{
   const unsigned rt = (word >> 21) & 0x1Fu;
   const unsigned ra = (word >> 16) & 0x1Fu;

   return emit_load_gpr(emitter, 3, ra) &&
          emit_d(emitter, 7, 0, 3, (int16_t) (word & 0xFFFFu)) &&
          emit_store_gpr(emitter, rt, 0);
}

/** @brief Emit `rlwinm`. */
static bool
emit_rlwinm(wii_recomp_emitter *emitter, uint32_t word)
{
   const unsigned rs = (word >> 21) & 0x1Fu;
   const unsigned ra = (word >> 16) & 0x1Fu;
   const unsigned sh = (word >> 11) & 0x1Fu;
   const unsigned mb = (word >> 6) & 0x1Fu;
   const unsigned me = (word >> 1) & 0x1Fu;

   if ((word & 1u) != 0) {
      return false;
   }
   return emit_load_gpr(emitter, 3, rs) &&
          emit_word(emitter, rlwinm_form(3, 0, sh, mb, me, false)) &&
          emit_store_gpr(emitter, ra, 0);
}

/** @brief Emit `srawi`. */
static bool
emit_srawi(wii_recomp_emitter *emitter, uint32_t word)
{
   const unsigned rs = (word >> 21) & 0x1Fu;
   const unsigned ra = (word >> 16) & 0x1Fu;
   const unsigned sh = (word >> 11) & 0x1Fu;

   if ((word & 1u) != 0) {
      return false;
   }
   return emit_load_gpr(emitter, 3, rs) &&
          emit_word(emitter, srawi_form(3, 0, sh, false)) &&
          emit_store_gpr(emitter, ra, 0);
}

/** @brief Emit an opcode-31 integer ALU instruction. */
static bool
emit_opcode31(wii_recomp_emitter *emitter, uint32_t word)
{
   const unsigned xo = (word >> 1) & 0x3FFu;
   const unsigned rt = (word >> 21) & 0x1Fu;
   const unsigned ra = (word >> 16) & 0x1Fu;
   const unsigned rb = (word >> 11) & 0x1Fu;

   if ((word & 1u) != 0) {
      /* Record forms update CR0, which this stage does not translate. */
      return false;
   }

   switch (xo) {
   case 0:     /* cmp */
      return emit_compare(emitter, word, false, false);
   case 19:    /* mfcr */
      return emit_mfcr(emitter, word);
   case 32:    /* cmpl */
      return emit_compare(emitter, word, false, true);
   case 144:   /* mtcrf */
      return emit_mtcrf(emitter, word);
   case 40:    /* subf */
   case 235:   /* mullw */
   case 266:   /* add */
      return emit_load_gpr(emitter, 3, ra) &&
             emit_load_gpr(emitter, 4, rb) &&
             emit_word(emitter, x_form(31, 0, 3, 4, xo, false)) &&
             emit_store_gpr(emitter, rt, 0);
   case 24:    /* slw */
   case 28:    /* and */
   case 124:   /* nor */
   case 316:   /* xor */
   case 444:   /* or: rA,rS,rB, so the result register is RA and the source is RS */
   case 536:   /* srw */
      return emit_load_gpr(emitter, 3, rt) &&
             emit_load_gpr(emitter, 4, rb) &&
             emit_word(emitter, x_form(31, 3, 0, 4, xo, false)) &&
             emit_store_gpr(emitter, ra, 0);
   case 104:   /* neg */
      return emit_load_gpr(emitter, 3, ra) &&
             emit_word(emitter, x_form(31, 0, 3, 0, 104, false)) &&
             emit_store_gpr(emitter, rt, 0);
   default:
      return false;
   }
}

/** @brief Emit one guest instruction, deferring the final branch to the block. */
static bool
emit_instruction(wii_recomp_emitter *emitter,
                 uint32_t word,
                 uint32_t pc,
                 const wii_recomp_ops *ops)
{
   const unsigned opcode = word >> 26;

   if (opcode >= 32u && opcode <= 47u) {
      return emit_memory(emitter, word, pc, ops);
   }

   switch (opcode) {
   case 7:     /* mulli */
      return emit_mulli(emitter, word);
   case 10:    /* cmpli */
   case 11:    /* cmpi */
      return emit_compare(emitter, word, true, opcode == 10u);
   case 14:    /* addi */
      return emit_add_immediate(emitter, word, 14);
   case 15:    /* addis */
      return emit_add_immediate(emitter, word, 15);
   case 21:    /* rlwinm */
      return emit_rlwinm(emitter, word);
   case 24:    /* ori */
   case 25:    /* oris */
   case 26:    /* xori */
   case 27:    /* xoris */
      return emit_logical_immediate(emitter, word, opcode);
   case 31:
      switch ((word >> 1) & 0x3FFu) {
      case 23:  /* lwzx */
      case 87:  /* lbzx */
      case 151: /* stwx */
      case 183: /* stwux */
      case 215: /* stbx */
      case 279: /* lhzx */
      case 343: /* lhax */
      case 407: /* sthx */
         return emit_memory(emitter, word, pc, ops);
      default:
         break;
      }
      if (((word >> 1) & 0x3FFu) == 824u) { /* srawi */
         return emit_srawi(emitter, word);
      }
      return emit_opcode31(emitter, word);
   case 16:    /* bc; the block end emits the transfer */
   case 18:    /* b / bl; the block end emits the transfer */
   case 19:    /* blr; the block end emits the transfer */
      return true;
   default:
      return false;
   }
}

/** @brief True when @p word is exactly `blr`. */
static bool
is_blr(uint32_t word)
{
   return (word >> 26) == 19 &&
          ((word >> 1) & 0x3FFu) == 16 &&
          ((word >> 21) & 0x1Fu) == 20 &&
          ((word >> 11) & 0x7u) == 0 &&
          (word & 1u) == 0;
}

bool
wii_recomp_emit_block(wii_recomp_emitter *emitter,
                      const wii_recomp_block *block,
                      const wii_recomp_ops *ops)
{
   const size_t start = emitter ? emitter->count : 0;
   const unsigned start_fixups = emitter ? emitter->exit_fixup_count : 0;

   if (!emitter || !block || !emitter->code || block->count == 0) {
      return false;
   }
   if (block->end != WII_RECOMP_END_LIMIT &&
       block->end != WII_RECOMP_END_EXTERNAL &&
       block->end != WII_RECOMP_END_BRANCH &&
       block->end != WII_RECOMP_END_CONDITIONAL &&
       block->end != WII_RECOMP_END_RETURN) {
      return false;
   }

   if (!emit_prologue(emitter)) {
      goto fail;
   }

   for (unsigned i = 0; i < block->count; i++) {
      if (!emit_instruction(emitter, block->words[i],
                            block->start_pc + (uint32_t) i * 4u, ops)) {
         goto fail;
      }
   }

   if (block->end == WII_RECOMP_END_BRANCH) {
      const uint32_t last = block->words[block->count - 1];

      if ((last >> 26) != 18 || !block->target_known) {
         goto fail;
      }
      if ((last & 1u) != 0 && !emit_store_lr(emitter, block->next_pc)) {
         goto fail;
      }
      if (!emit_store_pc(emitter, block->target)) {
         goto fail;
      }
   } else if (block->end == WII_RECOMP_END_CONDITIONAL) {
      const uint32_t last = block->words[block->count - 1];

      if ((last >> 26) != 16 || !block->target_known ||
          !emit_conditional_end(emitter, block, last)) {
         goto fail;
      }
   } else if (block->end == WII_RECOMP_END_RETURN) {
      if (!is_blr(block->words[block->count - 1])) {
         goto fail;
      }
      if (!emit_lwz(emitter, 0, lr_offset(), 31) ||
          !emit_stw(emitter, 0, pc_offset(), 31)) {
         goto fail;
      }
   } else if (!emit_store_pc(emitter, block->next_pc)) {
      goto fail;
   }

   {
      const size_t epilogue_index = emitter->count;

      for (unsigned i = 0; i < emitter->exit_fixup_count; i++) {
         if (!patch_bc(emitter, emitter->exit_fixups[i], epilogue_index)) {
            goto fail;
         }
      }
   }

   return emit_epilogue(emitter);

fail:
   emitter->count = start;
   emitter->exit_fixup_count = start_fixups;
   return false;
}

void
wii_recomp_emitter_init(wii_recomp_emitter *emitter,
                        uint32_t *code,
                        size_t capacity)
{
   if (!emitter) {
      return;
   }
   emitter->code = code;
   emitter->capacity = code ? capacity : 0;
   emitter->count = 0;
   emitter->overflow = false;
   emitter->exit_fixup_count = 0;
}
