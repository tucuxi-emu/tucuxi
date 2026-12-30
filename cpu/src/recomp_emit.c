/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file recomp_emit.c
 * @brief Emit Espresso code for integer basic blocks.
 *
 * Stages (c) and (d) of ADR 0009. Guest GPRs live in the wii_cpu context;
 * host r31 points at the context. Each guest operation loads its sources
 * into host r3 and r4, computes into r0 and stores the result. Memory
 * accesses reach RAM through a table (host r30) and call fault-aware helpers
 * for the rest, and instructions without a native form
 * call the interpreter through wii_recomp_execute.
 *
 * Without WII_RECOMP_OPT_REGS guest state lives only in the context between
 * instructions. With it a block keeps guest GPRs in host r20-r29, and the
 * context is complete at every helper call, fault and block exit.
 *
 * Contract for code that emits guest instructions:
 *  - emit_load_gpr(e, host, guest) means "host register `host` now holds guest
 *    register `guest`", emit_store_gpr(e, guest, host) "guest register `guest`
 *    takes the value in `host`". Both are safe anywhere, also on one side of a
 *    branch: they read and update a register that is already cached, and never
 *    change which registers are cached.
 *  - Never write r19-r31, never put a guest register in one yourself, and
 *    use gpr_offset() only through these functions.
 *  - emit_call_absolute() writes modified registers to the context before the
 *    call and reloads the cached ones after it, so the helper sees and may
 *    change any guest register. Every exit (emit_require_success,
 *    emit_branch_to_epilogue, emit_chain_exit) writes them back first.
 *  - gpr_in(), gpr_out() and gpr_set() do allocate cache registers: use them
 *    only in straight-line code. An instruction not listed in cache_aware()
 *    starts with an empty cache.
 *  - An exit to an address known only at run time puts it in r12 and uses
 *    emit_indirect_exit(), which may go straight to that address's block.
 *  - A slow path queued in emitter->slow[] must record `at_branch` and
 *    `at_resume`.
 *
 * With WII_RECOMP_OPT_CR a conditional branch tests host CR0 when it still
 * holds the guest CR field in question. emit_word() forgets that on any word
 * keeps_host_cr0() does not know; the context CR is always written.
 */

#include "wii/recomp_emit.h"

#include <stddef.h>
#include <string.h>

/* The host register that holds the chain budget (WII_RECOMP_OPT_EXITS). */
#define BUDGET_REG 19u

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

/** @brief Byte offset of paired-single slot 0 of guest FPR @p reg. */
static int
fpr_offset(unsigned reg)
{
   return (int) (offsetof(wii_cpu, fpr) + sizeof(double) * reg);
}

/** @brief Byte offset of paired-single slot 1 of guest FPR @p reg. */
static int
ps1_offset(unsigned reg)
{
   return (int) (offsetof(wii_cpu, ps1) + sizeof(double) * reg);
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

/** @brief Byte offset of the chaining budget in ::wii_cpu. */
static int
budget_offset(void)
{
   return (int) offsetof(wii_cpu, recomp_budget);
}

/** @brief Byte offset of the guest CTR in ::wii_cpu. */
static int
ctr_offset(void)
{
   return (int) offsetof(wii_cpu, ctr);
}

/**
 * @brief True when @p word leaves both host CR0 and the guest CR alone. Any
 *        word not listed is assumed not to.
 */
static bool
keeps_host_cr0(uint32_t word)
{
   const unsigned opcode = word >> 26;
   const unsigned xo = (word >> 1) & 0x3FFu;

   switch (opcode) {
   case 7: case 8: case 12: case 14: case 15:
   case 24: case 25: case 26: case 27:
      return true;
   case 20: case 21: case 23:
      return (word & 1u) == 0;
   case 31:
      return (word & 1u) == 0 && xo != 0 && xo != 32 && xo != 144;
   case 36: /* stw, except to the guest CR */
      return ((word >> 16) & 0x1Fu) != 31 ||
             (word & 0xFFFFu) != (uint32_t) cr_offset();
   default:
      return opcode >= 32 && opcode <= 55; /* loads and stores */
   }
}

static bool
emit_word(wii_recomp_emitter *emitter, uint32_t word)
{
   if (emitter->count >= emitter->capacity) {
      emitter->overflow = true;
      return false;
   }
   emitter->code[emitter->count++] = word;
   if (!keeps_host_cr0(word)) {
      emitter->cr0_field = -1;
   }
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

/* --- The register cache (WII_RECOMP_OPT_REGS) --- */

/** @brief Index of the cache register holding guest GPR @p guest, or -1. */
static int
cache_find(const wii_recomp_emitter *emitter, unsigned guest)
{
   for (unsigned i = 0; i < WII_RECOMP_CACHE_REGS; i++) {
      if (emitter->cache.guest[i] == (int8_t) guest) {
         return (int) i;
      }
   }
   return -1;
}

/** @brief Forget every cached register, without writing any. */
static void
cache_clear(wii_recomp_cache *cache)
{
   memset(cache->guest, -1, sizeof(cache->guest));
   cache->dirty = 0;
}

/**
 * @brief Store the modified registers to the context.
 *
 * The cache state is unchanged, so this is safe on one side of a branch: the
 * other side still holds the values and writes them later.
 */
static bool
cache_writeback(wii_recomp_emitter *emitter)
{
   for (unsigned i = 0; i < WII_RECOMP_CACHE_REGS; i++) {
      if ((emitter->cache.dirty & (1u << i)) != 0 &&
          !emit_stw(emitter, WII_RECOMP_CACHE_FIRST + i,
                    gpr_offset((unsigned) emitter->cache.guest[i]), 31)) {
         return false;
      }
   }
   return true;
}

/** @brief Write back and forget every cached register. Straight-line only. */
static bool
cache_flush(wii_recomp_emitter *emitter)
{
   if (!cache_writeback(emitter)) {
      return false;
   }
   cache_clear(&emitter->cache);
   return true;
}

/** @brief True when a register may be cached at this point. */
static bool
cache_allocates(const wii_recomp_emitter *emitter)
{
   return (emitter->optimise & WII_RECOMP_OPT_REGS) != 0 &&
          !emitter->cache_frozen;
}

/** @brief Note that cache entry @p i was just used. */
static void
cache_touch(wii_recomp_emitter *emitter, unsigned i)
{
   emitter->cache_used[i] = ++emitter->cache_clock;
}

/**
 * @brief Give guest GPR @p guest a cache register, evicting the least
 *        recently used. One instruction uses at most three, so it never
 *        evicts its own operands.
 */
static unsigned
cache_alloc(wii_recomp_emitter *emitter, unsigned guest)
{
   unsigned best = 0;

   for (unsigned i = 0; i < WII_RECOMP_CACHE_REGS; i++) {
      if (emitter->cache.guest[i] < 0) {
         best = i;
         break;
      }
      if (emitter->cache_used[i] < emitter->cache_used[best]) {
         best = i;
      }
   }
   if ((emitter->cache.dirty & (1u << best)) != 0) {
      /* A failed emission is seen by the next one: overflow is sticky. */
      (void) emit_stw(emitter, WII_RECOMP_CACHE_FIRST + best,
                      gpr_offset((unsigned) emitter->cache.guest[best]), 31);
      emitter->cache.dirty &= (uint16_t) ~(1u << best);
   }
   emitter->cache.guest[best] = (int8_t) guest;
   cache_touch(emitter, best);
   return best;
}

static bool
emit_load_gpr(wii_recomp_emitter *emitter, unsigned host, unsigned guest)
{
   const int i = cache_find(emitter, guest);

   if (i < 0) {
      return emit_lwz(emitter, host, gpr_offset(guest), 31);
   }
   cache_touch(emitter, (unsigned) i);
   return emit_word(emitter, x_form(31, WII_RECOMP_CACHE_FIRST + (unsigned) i,
                                    host, WII_RECOMP_CACHE_FIRST + (unsigned) i,
                                    444, false)); /* mr */
}

static bool
emit_store_gpr(wii_recomp_emitter *emitter, unsigned guest, unsigned host)
{
   const int i = cache_find(emitter, guest);

   if (i < 0) {
      return emit_stw(emitter, host, gpr_offset(guest), 31);
   }
   cache_touch(emitter, (unsigned) i);
   emitter->cache.dirty |= (uint16_t) (1u << i);
   return emit_word(emitter, x_form(31, host, WII_RECOMP_CACHE_FIRST +
                                    (unsigned) i, host, 444, false)); /* mr */
}

/**
 * @brief A host register holding guest GPR @p guest: its cache register, or
 *        @p scratch loaded from the context when nothing may be cached.
 */
static unsigned
gpr_in(wii_recomp_emitter *emitter, unsigned guest, unsigned scratch)
{
   int i = cache_find(emitter, guest);

   if (i >= 0) {
      cache_touch(emitter, (unsigned) i);
   } else if (cache_allocates(emitter)) {
      i = (int) cache_alloc(emitter, guest);
      (void) emit_lwz(emitter, WII_RECOMP_CACHE_FIRST + (unsigned) i,
                      gpr_offset(guest), 31);
   } else {
      (void) emit_lwz(emitter, scratch, gpr_offset(guest), 31);
      return scratch;
   }
   return WII_RECOMP_CACHE_FIRST + (unsigned) i;
}

/**
 * @brief The host register to compute the new value of guest GPR @p guest
 *        into: its cache register, or @p scratch. Follow the computation
 *        with gpr_done().
 */
static unsigned
gpr_out(wii_recomp_emitter *emitter, unsigned guest, unsigned scratch)
{
   int i = cache_find(emitter, guest);

   if (i >= 0) {
      cache_touch(emitter, (unsigned) i);
   } else if (cache_allocates(emitter)) {
      i = (int) cache_alloc(emitter, guest);
   } else {
      return scratch;
   }
   emitter->cache.dirty |= (uint16_t) (1u << i);
   return WII_RECOMP_CACHE_FIRST + (unsigned) i;
}

/** @brief Finish a gpr_out(): store the scratch register, if that was it. */
static bool
gpr_done(wii_recomp_emitter *emitter, unsigned guest, unsigned host)
{
   return host >= WII_RECOMP_CACHE_FIRST ||
          emit_stw(emitter, host, gpr_offset(guest), 31);
}

/** @brief Guest GPR @p guest takes @p host's value, cached where allowed. */
static bool
gpr_set(wii_recomp_emitter *emitter, unsigned guest, unsigned host)
{
   const unsigned out = gpr_out(emitter, guest, host);

   if (out == host) {
      return emit_stw(emitter, host, gpr_offset(guest), 31);
   }
   return emit_word(emitter, x_form(31, host, out, host, 444, false));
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
emit_cr_field_from_cr0(wii_recomp_emitter *emitter, unsigned field,
                       bool integer)
{
   const unsigned shift = (32u - field * 4u) & 31u;
   const unsigned mb = field * 4u;
   const unsigned me = field * 4u + 3u;

   if ((emitter->optimise & WII_RECOMP_OPT_CR) != 0) {
      /* rlwimi puts XER[SO] over the host's in one step, and inserts the
       * rotated field into the guest CR in another. */
      const bool ok =
         emit_word(emitter, mfcr_form(0)) &&
         (!integer ||
          (emit_lwz(emitter, 4, xer_offset(), 31) &&
           emit_word(emitter, rlwimi_form(4, 0, 29, 3, 3)))) &&
         emit_lwz(emitter, 3, cr_offset(), 31) &&
         emit_word(emitter, rlwimi_form(0, 3, shift, mb, me)) &&
         emit_stw(emitter, 3, cr_offset(), 31);

      /* mfcr, loads, rlwimi and the store all leave CR0 as it was. */
      emitter->cr0_field = ok ? (int) field : -1;
      return ok;
   }
   return emit_word(emitter, mfcr_form(0)) &&
          (!integer ||
           (emit_word(emitter, rlwinm_form(0, 0, 0, 0, 2, false)) &&
            emit_lwz(emitter, 4, xer_offset(), 31) &&
            emit_word(emitter, rlwinm_form(4, 4, 29, 3, 3, false)) &&
            emit_word(emitter, x_form(31, 0, 0, 4, 444, false)))) &&
          emit_word(emitter, rlwinm_form(0, 0, shift, mb, me, false)) &&
          emit_lwz(emitter, 3, cr_offset(), 31) &&
          emit_word(emitter, rlwimi_form(0, 3, 0, mb, me)) &&
          emit_stw(emitter, 3, cr_offset(), 31);
}

/**
 * @brief Set guest CR0 from the result in host r0, as a record form does.
 *
 * The interpreter compares the 32-bit result with zero as a signed value and
 * copies SO from the guest XER; the host's own record forms would take SO
 * from the host XER, so the compare is explicit.
 */
static bool
emit_record_cr0_of(wii_recomp_emitter *emitter, unsigned host)
{
   return emit_word(emitter, cmpi_form(11u, host, 0)) &&
          emit_cr_field_from_cr0(emitter, 0, true);
}

/**
 * @brief Copy host XER[CA] into the guest XER.
 *
 * Host carry-setting instructions (`srawi`, `addic`, ...) write the host XER, which belongs
 * to the C runtime between instructions; the guest's CA lives in the context.
 */
static bool
emit_guest_carry_from_host(wii_recomp_emitter *emitter)
{
   return emit_word(emitter, spr_form(31, 4, 1, 339)) && /* mfxer r4 */
          emit_lwz(emitter, 3, xer_offset(), 31) &&
          emit_word(emitter, rlwimi_form(4, 3, 0, 2, 2)) &&
          emit_stw(emitter, 3, xer_offset(), 31);
}

/** @brief Copy the guest XER[CA] into the host XER. Clobbers r5. */
static bool
emit_host_carry_from_guest(wii_recomp_emitter *emitter)
{
   /* CA to bit 0; doubling the word then carries exactly when it was set. */
   return emit_lwz(emitter, 5, xer_offset(), 31) &&
          emit_word(emitter, rlwinm_form(5, 5, 2, 0, 0, false)) &&
          emit_word(emitter, x_form(31, 5, 5, 5, 10, false)); /* addc */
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
      const unsigned a = gpr_in(emitter, ra, 3);

      if (!emit_word(emitter, cmpi_form(is_unsigned ? 10u : 11u, a,
                                        (int16_t) (word & 0xFFFFu)))) {
         return false;
      }
   } else {
      const unsigned rb = (word >> 11) & 0x1Fu;
      const unsigned a = gpr_in(emitter, ra, 3);
      const unsigned b = gpr_in(emitter, rb, 4);

      if (!emit_word(emitter, cmp_form(is_unsigned ? 32u : 0u, a, b))) {
         return false;
      }
   }

   return emit_cr_field_from_cr0(emitter, field, true);
}

/** @brief Emit guest `mfcr`. */
static bool
emit_mfcr(wii_recomp_emitter *emitter, uint32_t word)
{
   const unsigned rt = (word >> 21) & 0x1Fu;

   const unsigned out = gpr_out(emitter, rt, 0);

   return emit_lwz(emitter, out, cr_offset(), 31) &&
          gpr_done(emitter, rt, out);
}

/** @brief Emit guest `mtcrf` for the fields selected by CRM. */
static bool
emit_mtcrf(wii_recomp_emitter *emitter, uint32_t word)
{
   const unsigned crm = (word >> 12) & 0xFFu;
   const unsigned rs = (word >> 21) & 0x1Fu;

   const unsigned source = gpr_in(emitter, rs, 3);

   if (!emit_lwz(emitter, 4, cr_offset(), 31)) {
      return false;
   }

   for (unsigned field = 0; field < 8; field++) {
      if ((crm & (0x80u >> field)) != 0) {
         const unsigned mb = field * 4u;
         const unsigned me = field * 4u + 3u;

         if (!emit_word(emitter, rlwimi_form(source, 4, 0, mb, me))) {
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

   if ((emitter->optimise & WII_RECOMP_OPT_CR) != 0) {
      /* The record forms compare with zero as they go. */
      if (bo == 12u || bo == 4u) {
         return emit_lwz(emitter, 0, cr_offset(), 31) &&
                emit_word(emitter, rlwinm_form(0, 0, 0, bi, bi, true));
      }
      if (bo == 16u || bo == 18u) {
         return emit_lwz(emitter, 3, ctr_offset(), 31) &&
                emit_d(emitter, 13, 3, 3, -1) && /* addic. */
                emit_stw(emitter, 3, ctr_offset(), 31);
      }
      return false;
   }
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

static bool
emit_chain_exit(wii_recomp_emitter *emitter, uint32_t target);

/** @brief Emit a host `bc` that branches when the guest's would; the caller
 *         patches its target. */
static bool
emit_taken_branch(wii_recomp_emitter *emitter, unsigned bo, unsigned bi,
                  size_t *taken_branch)
{
   const unsigned condition = bo & ~1u;

   if ((condition == 12u || condition == 4u) && (bi & 3u) != 3u &&
       emitter->cr0_field == (int) (bi >> 2)) {
      /* Host CR0 still holds the field's LT, GT and EQ: test it directly.
       * SO is not the guest's, so bit 3 reads the context. */
      return emit_bc_placeholder(emitter, condition, bi & 3u, taken_branch);
   }
   if (!emit_condition(emitter, bo, bi)) {
      return false;
   }
   /* bne is BO=4; beq is BO=12. BI=2 selects CR0[EQ]. */
   return emit_bc_placeholder(emitter,
                              condition == 12u || condition == 16u ? 4u : 12u,
                              2u, taken_branch);
}

/** @brief Emit the exit paths of a conditional branch block. */
static bool
emit_conditional_end(wii_recomp_emitter *emitter,
                     const wii_recomp_block *block,
                     uint32_t last)
{
   const unsigned bo = (last >> 21) & 0x1Fu;
   const unsigned bi = (last >> 16) & 0x1Fu;
   size_t taken_branch;

   if ((last & 1u) != 0 && !emit_store_lr(emitter, block->next_pc)) {
      return false;
   }

   if ((bo & ~1u) == 20u) {
      return emit_chain_exit(emitter, block->target);
   }
   if (!emit_taken_branch(emitter, bo, bi, &taken_branch)) {
      return false;
   }
   if (!emit_chain_exit(emitter, block->next_pc)) {
      return false;
   }
   if (!patch_bc(emitter, taken_branch, emitter->count)) {
      return false;
   }
   return emit_chain_exit(emitter, block->target);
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
   if (!cache_writeback(emitter) ||
       !emit_load_constant(emitter, 12, address) ||
       !emit_word(emitter, spr_form(31, 12, 9, 467)) ||
       !emit_word(emitter, 0x4E800421u)) {
      return false;
   }
   /* The helper may have changed guest registers. */
   for (unsigned i = 0; i < WII_RECOMP_CACHE_REGS; i++) {
      if (emitter->cache.guest[i] >= 0 &&
          !emit_lwz(emitter, WII_RECOMP_CACHE_FIRST + i,
                    gpr_offset((unsigned) emitter->cache.guest[i]), 31)) {
         return false;
      }
   }
   return true;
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

   if (emitter->exit_fixup_count >= WII_ARRAY_SIZE(emitter->exit_fixups)) {
      return false;
   }
   if (!cache_writeback(emitter) ||
       !emit_word(emitter, cmpi_form(11u, 3u, 0)) ||
       !emit_bc_placeholder(emitter, 12u, 2u, &index)) {
      return false;
   }
   emitter->exit_fixups[emitter->exit_fixup_count++] = index;
   return true;
}

/** @brief Emit an unconditional branch to the epilogue, patched later. */
static bool
emit_branch_to_epilogue(wii_recomp_emitter *emitter)
{
   size_t index;

   if (emitter->exit_fixup_count >= WII_ARRAY_SIZE(emitter->exit_fixups) ||
       !cache_writeback(emitter) ||
       !emit_bc_placeholder(emitter, 20u, 0u, &index)) {
      return false;
   }
   emitter->exit_fixups[emitter->exit_fixup_count++] = index;
   return true;
}

/**
 * @brief Emit a direct exit to @p target that chains while budget lasts.
 *
 *     lwz   r0,budget(r31)
 *     cmpwi r0,0
 *     ble   slow
 *     b     slow          ; chain slot: becomes `b target_chain_entry`
 *   slow:
 *     (store target to cpu->pc)
 *     b     epilogue
 */
static bool
budget_in_register(const wii_recomp_emitter *emitter)
{
   const uint32_t both = WII_RECOMP_OPT_REGS | WII_RECOMP_OPT_EXITS;

   return (emitter->optimise & both) == both;
}

static bool
emit_chain_exit(wii_recomp_emitter *emitter, uint32_t target)
{
   size_t ble;
   size_t slot;

   if (emitter->exit_count >= WII_RECOMP_MAX_EXITS ||
       !cache_writeback(emitter) ||
       (!budget_in_register(emitter) &&
        !emit_lwz(emitter, 0, budget_offset(), 31)) ||
       !emit_word(emitter, cmpi_form(11u, budget_in_register(emitter)
                                             ? BUDGET_REG : 0u, 0)) ||
       !emit_bc_placeholder(emitter, 4u, 1u, &ble)) {
      return false;
   }
   slot = emitter->count;
   if (!emit_word(emitter, WII_RECOMP_UNLINKED) ||
       !patch_bc(emitter, ble, emitter->count) ||
       !emit_store_pc(emitter, target) ||
       !emit_branch_to_epilogue(emitter)) {
      return false;
   }
   emitter->exits[emitter->exit_count].index = slot;
   emitter->exits[emitter->exit_count].target = target;
   emitter->exit_count++;
   return true;
}

/**
 * @brief Emit an exit to the guest address in host r12, whose low two bits
 *        are clear.
 *
 * With WII_RECOMP_OPT_JUMPS and a jump table, look the address up and chain
 * to its block while budget lasts:
 *
 *     cmpwi  r19,0            ; or the budget from the context, in r0
 *     ble    slow
 *     rlwinm r11,r12,1,...    ; the table offset of its slot
 *     addis  r11,r11,table@ha
 *     lwz    r0,table@l(r11)
 *     cmpw   r0,r12
 *     bne    slow
 *     lwz    r0,table@l+4(r11)
 *     mtctr  r0
 *     bctr
 *   slow:
 *     stw    r12,pc(r31)
 *     b      epilogue
 */
static bool
emit_indirect_exit(wii_recomp_emitter *emitter)
{
   size_t ble;
   size_t bne;

   if (!cache_writeback(emitter)) {
      return false;
   }
   if ((emitter->optimise & WII_RECOMP_OPT_JUMPS) != 0 &&
       emitter->jump_table != 0) {
      const int32_t low = (int16_t) (emitter->jump_table & 0xFFFFu);
      const uint32_t high = (emitter->jump_table - (uint32_t) low) >> 16;

      if ((!budget_in_register(emitter) &&
           !emit_lwz(emitter, 0, budget_offset(), 31)) ||
          !emit_word(emitter, cmpi_form(11u, budget_in_register(emitter)
                                                ? BUDGET_REG : 0u, 0)) ||
          !emit_bc_placeholder(emitter, 4u, 1u, &ble) ||
          !emit_word(emitter, rlwinm_form(12, 11, 1,
                                          29u - WII_RECOMP_JUMP_BITS, 28,
                                          false)) ||
          !emit_d(emitter, 15, 11, 11, (int32_t) high) ||
          !emit_lwz(emitter, 0, low, 11) ||
          !emit_word(emitter, cmp_form(0, 0, 12)) ||
          !emit_bc_placeholder(emitter, 4u, 2u, &bne) ||
          /* The table is 8-byte aligned, so low + 4 stays in range. */
          !emit_lwz(emitter, 0, low + 4, 11) ||
          !emit_word(emitter, spr_form(31, 0, 9, 467)) ||
          !emit_word(emitter, 0x4E800420u) ||
          !patch_bc(emitter, ble, emitter->count) ||
          !patch_bc(emitter, bne, emitter->count)) {
         return false;
      }
   }
   return emit_stw(emitter, 12, pc_offset(), 31) &&
          emit_branch_to_epilogue(emitter);
}

/** @brief Emit the exits of a block that ends in `bclr` or `bcctr`. */
static bool
emit_indirect_end(wii_recomp_emitter *emitter, const wii_recomp_block *block,
                  uint32_t last)
{
   const unsigned xo = (last >> 1) & 0x3FFu;
   const unsigned bo = (last >> 21) & 0x1Fu;
   const unsigned bi = (last >> 16) & 0x1Fu;
   const unsigned condition = bo & ~1u;
   size_t taken_branch;

   if ((last >> 26) != 19 || (xo != 16 && xo != 528) ||
       /* bcctr cannot count down the register it branches to. */
       (xo == 528 && condition != 20u && condition != 12u &&
        condition != 4u)) {
      return false;
   }
   /* The branch ignores the low two bits, which LR and CTR keep. Read the
    * target first: bclrl replaces LR. */
   if (!emit_lwz(emitter, 12, xo == 16 ? lr_offset() : ctr_offset(), 31) ||
       !emit_word(emitter, rlwinm_form(12, 12, 0, 0, 29, false)) ||
       ((last & 1u) != 0 && !emit_store_lr(emitter, block->next_pc))) {
      return false;
   }
   if (condition == 20u) {
      return emit_indirect_exit(emitter);
   }
   return emit_taken_branch(emitter, bo, bi, &taken_branch) &&
          emit_chain_exit(emitter, block->next_pc) &&
          patch_bc(emitter, taken_branch, emitter->count) &&
          emit_indirect_exit(emitter);
}

void
wii_recomp_jump_table_clear(wii_recomp_jump *table)
{
   for (unsigned i = 0; i < WII_RECOMP_JUMP_SLOTS; i++) {
      table[i].pc = WII_RECOMP_JUMP_EMPTY;
      table[i].chain = 0;
   }
}

unsigned
wii_recomp_jump_slot(uint32_t pc)
{
   return (pc >> 2) & (WII_RECOMP_JUMP_SLOTS - 1u);
}

/**
 * @brief Count the block run and charge its instructions to the budget.
 *
 * Uses r11, not r0: `addi` with RA=0 adds to the constant zero.
 */
static bool
emit_block_entry(wii_recomp_emitter *emitter, unsigned instructions)
{
   if ((emitter->optimise & WII_RECOMP_OPT_EXITS) != 0 &&
       emitter->run_counter != 0) {
      /* The counter's low half is the displacement of both accesses. */
      const int32_t low = (int16_t) (emitter->run_counter & 0xFFFFu);
      const uint32_t high = (emitter->run_counter - (uint32_t) low) >> 16;

      if (!emit_d(emitter, 15, 12, 0, (int32_t) high) ||
          !emit_lwz(emitter, 11, low, 12) ||
          !emit_d(emitter, 14, 11, 11, 1) ||
          !emit_stw(emitter, 11, low, 12)) {
         return false;
      }
   } else if (emitter->run_counter != 0 &&
       (!emit_load_constant(emitter, 12, emitter->run_counter) ||
        !emit_lwz(emitter, 11, 0, 12) ||
        !emit_d(emitter, 14, 11, 11, 1) ||
        !emit_stw(emitter, 11, 0, 12))) {
      return false;
   }
   if (budget_in_register(emitter)) {
      return emit_d(emitter, 14, BUDGET_REG, BUDGET_REG,
                    -(int32_t) instructions);
   }
   return emit_lwz(emitter, 11, budget_offset(), 31) &&
          emit_d(emitter, 14, 11, 11, -(int32_t) instructions) &&
          emit_stw(emitter, 11, budget_offset(), 31);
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
   const unsigned base = gpr_in(emitter, ra, 4);

   return emit_d(emitter, 14, 4, base, displacement);
}

/** @brief Compute an X-form address (RA or zero plus RB) into host r4. */
static bool
emit_address_x(wii_recomp_emitter *emitter, uint32_t word)
{
   const unsigned ra = (word >> 16) & 0x1Fu;
   const unsigned rb = (word >> 11) & 0x1Fu;

   unsigned base = 4;

   if (ra == 0 && cache_allocates(emitter)) {
      return emit_mr(emitter, 4, gpr_in(emitter, rb, 5));
   }
   if (ra == 0) {
      if (!emit_li(emitter, 4, 0)) {
         return false;
      }
   } else {
      base = gpr_in(emitter, ra, 4);
   }
   const unsigned index = gpr_in(emitter, rb, 5);

   return emit_word(emitter, x_form(31, 4, base, index, 266, false));
}

/**
 * @brief Put the guest FPSCR into the host's before native FP arithmetic.
 *
 * The state stays there over the following instructions, so a run of
 * arithmetic pays once. mtfsf takes the low word of f0, so the doubleword
 * starts 4 bytes before the field.
 */
static bool
emit_fp_enter(wii_recomp_emitter *emitter)
{
   if (emitter->fp_live) {
      return true;
   }
   emitter->fp_live = true;
   return emit_d(emitter, 50, 0, 31, (int) offsetof(wii_cpu, fpscr) - 4) &&
          emit_word(emitter, 0xFDFE058Eu); /* mtfsf 0xFF,f0 */
}

/** @brief Store the guest FPSCR back and give C code its own mode. */
static bool
emit_fp_save(wii_recomp_emitter *emitter)
{
   return emit_word(emitter, 0xFC00048Eu) && /* mffs f0 */
          emit_d(emitter, 14, 11, 31, (int) offsetof(wii_cpu, fpscr)) &&
          emit_word(emitter, x_form(31, 0, 0, 11, 983, false)) && /* stfiwx */
          emit_word(emitter, 0xFF80010Cu | /* mtfsfi 7,NI|RN */
                             ((emitter->native_fp & 0xFu) << 12));
}

/** @brief End a run of native FP arithmetic, if one is open. */
static bool
emit_fp_leave(wii_recomp_emitter *emitter)
{
   if (!emitter->fp_live) {
      return true;
   }
   emitter->fp_live = false;
   return emit_fp_save(emitter);
}

/** @brief Load guest FPR @p reg (slot 0) into host FPR @p host. */
static bool
emit_load_fpr(wii_recomp_emitter *emitter, unsigned host, unsigned reg)
{
   return emit_d(emitter, 50, host, 31, fpr_offset(reg));
}

/**
 * @brief Emit scalar FP arithmetic, moves, conversions and compares.
 *
 * The guest's FPU is the host's, so the instruction itself runs, on host
 * f0-f3. The reciprocal estimates stay with the interpreter's tables.
 */
static bool
emit_fp_arithmetic(wii_recomp_emitter *emitter, uint32_t word)
{
   const bool single = (word >> 26) == 59;
   const unsigned rt = (word >> 21) & 0x1Fu;
   const unsigned a = (word >> 16) & 0x1Fu;
   const unsigned b = (word >> 11) & 0x1Fu;
   const unsigned c = (word >> 6) & 0x1Fu;
   const unsigned xo = (word >> 1) & 0x3FFu;
   bool both_slots = single;
   bool ok;

   if (emitter->native_fp == 0 || (word & 1u) != 0) {
      return false;
   }

   switch (xo & 0x1Fu) {
   case 18: /* fdiv */
   case 20: /* fsub */
   case 21: /* fadd */
      if (c != 0) {
         return false;
      }
      ok = emit_fp_enter(emitter) && emit_load_fpr(emitter, 1, a) &&
           emit_load_fpr(emitter, 2, b);
      break;
   case 25: /* fmul */
      if (b != 0) {
         return false;
      }
      ok = emit_fp_enter(emitter) && emit_load_fpr(emitter, 1, a) &&
           emit_load_fpr(emitter, 3, c);
      break;
   case 23: /* fsel */
      if (single) {
         return false;
      }
      ok = emit_load_fpr(emitter, 1, a) && emit_load_fpr(emitter, 2, b) &&
           emit_load_fpr(emitter, 3, c);
      break;
   case 28: /* fmsub */
   case 29: /* fmadd */
   case 30: /* fnmsub */
   case 31: /* fnmadd */
      ok = emit_fp_enter(emitter) && emit_load_fpr(emitter, 1, a) &&
           emit_load_fpr(emitter, 2, b) && emit_load_fpr(emitter, 3, c);
      break;
   default:
      if (single) {
         return false;
      }
      switch (xo) {
      case 0:   /* fcmpu */
      case 32:  /* fcmpo */
         return emit_fp_enter(emitter) && emit_load_fpr(emitter, 1, a) &&
                emit_load_fpr(emitter, 2, b) &&
                emit_word(emitter, x_form(63, 0, 1, 2, xo, false)) &&
                emit_cr_field_from_cr0(emitter, (word >> 23) & 7u, false);
      case 12:  /* frsp */
         both_slots = true;
         ok = emit_fp_enter(emitter);
         break;
      case 14:  /* fctiw */
      case 15:  /* fctiwz */
         ok = emit_fp_enter(emitter);
         break;
      case 40:  /* fneg */
      case 72:  /* fmr */
      case 136: /* fnabs */
      case 264: /* fabs */
         ok = true;
         break;
      default:
         return false;
      }
      ok = ok && emit_load_fpr(emitter, 2, b);
      break;
   }
   /* The guest's word with its registers renamed: D=f0, A=f1, B=f2, C=f3.
    * Fields it leaves zero stay zero. */
   const uint32_t host = (word & 0xFC00003Eu) |
                         ((xo & 0x1Fu) >= 18u ? (1u << 16) : 0u) |
                         ((xo & 0x1Fu) == 25u ? 0u : (2u << 11)) |
                         ((xo & 0x1Fu) >= 18u && (xo & 0x1Fu) != 18u &&
                          (xo & 0x1Fu) != 20u && (xo & 0x1Fu) != 21u
                             ? (3u << 6) : 0u) |
                         ((xo & 0x1Fu) < 18u ? (word & 0x7C0u) : 0u);
   return ok && emit_word(emitter, host) &&
          emit_d(emitter, 54, 0, 31, fpr_offset(rt)) &&
          (!both_slots || emit_d(emitter, 54, 0, 31, ps1_offset(rt)));
}

/**
 * @brief Load guest FPR @p reg, both slots, into host FPR @p host.
 *
 * Uses host f4. The merge reads only the first slot of its two inputs, so
 * whatever `lfd` leaves in their second slots does not matter.
 */
static bool
emit_load_pair(wii_recomp_emitter *emitter, unsigned host, unsigned reg)
{
   return emit_load_fpr(emitter, host, reg) &&
          emit_d(emitter, 50, 4, 31, ps1_offset(reg)) &&
          emit_word(emitter, x_form(4, host, host, 4, 528, false)); /* ps_merge00 */
}

/** @brief Store both slots of host f0 in guest FPR @p reg, clobbering f0. */
static bool
emit_store_pair(wii_recomp_emitter *emitter, unsigned reg)
{
   return emit_d(emitter, 54, 0, 31, fpr_offset(reg)) &&
          emit_word(emitter, x_form(4, 0, 0, 0, 624, false)) && /* ps_merge11 */
          emit_d(emitter, 54, 0, 31, ps1_offset(reg));
}

/** @brief Whether paired singles may be emitted natively. */
static bool
native_paired(const wii_recomp_emitter *emitter)
{
   const uint32_t both = WII_RECOMP_NATIVE_FP | WII_RECOMP_NATIVE_PS;

   return (emitter->native_fp & both) == both;
}

/**
 * @brief Emit paired-single arithmetic, moves, merges and selects.
 *
 * As emit_fp_arithmetic(): the guest's instruction runs on host f0-f3.
 * Compares, reciprocal estimates, record forms and dcbz_l return false.
 */
static bool
emit_paired_arithmetic(wii_recomp_emitter *emitter, uint32_t word)
{
   const unsigned rt = (word >> 21) & 0x1Fu;
   const unsigned a = (word >> 16) & 0x1Fu;
   const unsigned b = (word >> 11) & 0x1Fu;
   const unsigned c = (word >> 6) & 0x1Fu;
   const unsigned xo = (word >> 1) & 0x3FFu;
   bool use_a = true;
   bool use_b = true;
   bool use_c = false;
   bool arithmetic = false;
   uint32_t host;

   if (!native_paired(emitter) || (word & 1u) != 0) {
      return false;
   }

   switch (xo) {
   case 40:  /* ps_neg */
   case 72:  /* ps_mr */
   case 136: /* ps_nabs */
   case 264: /* ps_abs */
      if (a != 0) {
         return false;
      }
      use_a = false;
      host = word & 0xFC0007FEu;
      break;
   case 528: /* ps_merge00 */
   case 560: /* ps_merge01 */
   case 592: /* ps_merge10 */
   case 624: /* ps_merge11 */
      host = word & 0xFC0007FEu;
      break;
   default:
      if (xo == 0 || xo == 32 || xo == 64 || xo == 96 || xo == 1014) {
         return false; /* compares and dcbz_l */
      }
      /* The A forms: a five-bit opcode, with FRC in bits 21-25. */
      host = word & 0xFC00003Eu;
      arithmetic = true;
      switch (xo & 0x1Fu) {
      case 18: /* ps_div */
      case 20: /* ps_sub */
      case 21: /* ps_add */
         if (c != 0) {
            return false;
         }
         break;
      case 12: /* ps_muls0 */
      case 13: /* ps_muls1 */
      case 25: /* ps_mul */
         if (b != 0) {
            return false;
         }
         use_b = false;
         use_c = true;
         break;
      case 23: /* ps_sel */
         arithmetic = false;
         use_c = true;
         break;
      case 10: /* ps_sum0 */
      case 11: /* ps_sum1 */
      case 14: /* ps_madds0 */
      case 15: /* ps_madds1 */
      case 28: /* ps_msub */
      case 29: /* ps_madd */
      case 30: /* ps_nmsub */
      case 31: /* ps_nmadd */
         use_c = true;
         break;
      default:
         return false;
      }
      break;
   }

   /* The guest's word with D=f0, A=f1, B=f2, C=f3; unused fields stay 0. */
   host |= (use_a ? 1u << 16 : 0u) | (use_b ? 2u << 11 : 0u) |
           (use_c ? 3u << 6 : 0u);
   return (!arithmetic || emit_fp_enter(emitter)) &&
          (!use_a || emit_load_pair(emitter, 1, a)) &&
          (!use_b || emit_load_pair(emitter, 2, b)) &&
          (!use_c || emit_load_pair(emitter, 3, c)) &&
          emit_word(emitter, host) &&
          emit_store_pair(emitter, rt);
}

/** @brief The operands of a psq_l, psq_st or one of their variants. */
typedef struct quantized_access
{
   unsigned fr;
   unsigned ra;
   unsigned gqr;
   bool store;
   bool one;    /**< W: a single element. */
   bool update;
   bool indexed;
} quantized_access;

/** @brief Decode opcodes 56, 57, 60, 61 and the indexed forms in opcode 4. */
static bool
decode_quantized(uint32_t word, quantized_access *q)
{
   const unsigned opcode = word >> 26;
   const unsigned xo = (word >> 1) & 0x3Fu;

   q->fr = (word >> 21) & 0x1Fu;
   q->ra = (word >> 16) & 0x1Fu;
   q->indexed = opcode == 4;
   if (q->indexed) {
      if ((xo != 6 && xo != 7 && xo != 38 && xo != 39) || (word & 1u) != 0) {
         return false;
      }
      q->store = (xo & 1u) != 0;
      q->update = xo >= 38;
      q->one = ((word >> 10) & 1u) != 0;
      q->gqr = (word >> 7) & 7u;
   } else {
      q->store = opcode >= 60;
      q->update = (opcode & 1u) != 0;
      q->one = ((word >> 15) & 1u) != 0;
      q->gqr = (word >> 12) & 7u;
   }
   return true;
}

/** @brief Compute the address of a quantized access into host r4. */
static bool
emit_quantized_address(wii_recomp_emitter *emitter,
                       const quantized_access *q,
                       uint32_t word)
{
   /* A 12-bit signed displacement. */
   const int32_t d = (int32_t) ((word & 0xFFFu) ^ 0x800u) - 0x800;

   if (q->indexed) {
      return emit_address_x(emitter, word);
   }
   if (q->ra == 0) {
      return emit_li(emitter, 4, d);
   }
   return emit_d(emitter, 14, 4, gpr_in(emitter, q->ra, 4), d);
}

/** @brief Move floats between the RAM at host r6 and the guest FPR. */
static bool
emit_float_move(wii_recomp_emitter *emitter, const quantized_access *q)
{
   const int ps0 = fpr_offset(q->fr);
   const int ps1 = ps1_offset(q->fr);

   if (q->store) {
      return emit_d(emitter, 50, 0, 31, ps0) && emit_d(emitter, 52, 0, 6, 0) &&
             (q->one || (emit_d(emitter, 50, 0, 31, ps1) &&
                         emit_d(emitter, 52, 0, 6, 4)));
   }
   if (!emit_d(emitter, 48, 0, 6, 0) || !emit_d(emitter, 54, 0, 31, ps0)) {
      return false;
   }
   if (!q->one) {
      return emit_d(emitter, 48, 0, 6, 4) && emit_d(emitter, 54, 0, 31, ps1);
   }
   /* The second slot of a single element becomes 1.0. */
   return emit_load_constant(emitter, 0, 0x3FF00000u) &&
          emit_stw(emitter, 0, ps1, 31) &&
          emit_li(emitter, 0, 0) &&
          emit_stw(emitter, 0, ps1 + 4, 31);
}

/**
 * @brief Emit a quantized load or store, inline for floats in RAM.
 *
 * The GQR is read when the block runs. A type other than float, an unaligned
 * or unmapped address (MMIO, the GX pipe) and a pair that crosses a RAM
 * table page leave for the interpreter, which does the whole instruction.
 * No GQR or paired-single instruction of the host is used.
 */
static bool
emit_quantized(wii_recomp_emitter *emitter,
               uint32_t word,
               uint32_t pc,
               const wii_recomp_ops *ops)
{
   const int gqr_base = (int) offsetof(wii_cpu, spr_high);
   quantized_access q;
   wii_recomp_slow_path *slow;

   if (!ops || !native_paired(emitter) || ops->ram_table == 0 ||
       ops->execute == 0 || !decode_quantized(word, &q) ||
       (q.update && q.ra == 0) ||
       emitter->slow_count >= WII_ARRAY_SIZE(emitter->slow)) {
      return false;
   }
   slow = &emitter->slow[emitter->slow_count];
   slow->access = (wii_recomp_access) {
      .word = word, .pc = pc, .helper = ops->execute, .kind = 4, .size = 4,
      .indexed = q.indexed,
   };
   slow->fp_live = emitter->fp_live;
   slow->guard_count = 0;

   /* The address first: it may cache registers, and every branch below has to
    * leave with the same ones cached. */
   if (!emit_quantized_address(emitter, &q, word)) {
      return false;
   }
   slow->at_branch = emitter->cache;

   /* The type: bits 0-2 of the GQR for a store, 16-18 for a load. */
   if (!emit_lwz(emitter, 0, gqr_base + 4 * (int) q.gqr, 31) ||
       !emit_word(emitter, rlwinm_form(0, 0, q.store ? 0 : 16, 29, 31, true)) ||
       !emit_bc_placeholder(emitter, 4u, 2u,
                            &slow->guards[slow->guard_count++]) ||
       !emit_word(emitter, rlwinm_form(4, 5, 11, 19, 29, false)) ||
       !emit_word(emitter, x_form(31, 5, 30, 5, 23, false)) ||
       !emit_word(emitter, cmpi_form(11u, 5u, 0)) ||
       !emit_bc_placeholder(emitter, 12u, 2u, &slow->branch)) {
      return false;
   }
   /* The second element must not start on the next 8 MiB page. */
   if (!q.one &&
       (!emit_d(emitter, 14, 6, 4, 4) ||
        !emit_word(emitter, rlwinm_form(6, 6, 0, 9, 31, true)) ||
        !emit_bc_placeholder(emitter, 12u, 2u,
                             &slow->guards[slow->guard_count++]))) {
      return false;
   }
   if (!emit_word(emitter, x_form(31, 6, 5, 4, 266, false)) || /* add */
       !emit_float_move(emitter, &q) ||
       (q.update && !gpr_set(emitter, q.ra, 4))) {
      return false;
   }
   slow->at_resume = emitter->cache;
   slow->resume = emitter->count;
   emitter->slow_count++;
   return true;
}

/** @brief Compute the address of @p access into host r4. */
static bool
emit_address(wii_recomp_emitter *emitter, const wii_recomp_access *access)
{
   return access->indexed ? emit_address_x(emitter, access->word)
                          : emit_address_d(emitter, access->word);
}

/** @brief Call the helper for @p access, whose address is in host r4. */
static bool
emit_access_call(wii_recomp_emitter *emitter, const wii_recomp_access *access)
{
   const int32_t rt = (int32_t) ((access->word >> 21) & 0x1Fu);
   bool ok = emit_mr(emitter, 3, 31);

   switch (access->kind) {
   case 0:
      ok = ok && emit_li(emitter, 5, access->size) &&
           emit_li(emitter, 6, access->sign_extend ? 1 : 0) &&
           emit_li(emitter, 7, rt);
      break;
   case 1:
      ok = ok && emit_li(emitter, 5, access->size) &&
           emit_load_gpr(emitter, 6, (unsigned) rt);
      break;
   case 3:
      ok = ok && emit_li(emitter, 5, 4) &&
           emit_lwz(emitter, 6, fpr_offset((unsigned) rt) + 4, 31);
      break;
   case 4: /* wii_recomp_execute(cpu, pc, word) */
      ok = ok && emit_load_constant(emitter, 4, access->pc) &&
           emit_load_constant(emitter, 5, access->word);
      break;
   default:
      ok = ok && emit_li(emitter, 5, access->fp_kind) &&
           emit_li(emitter, 6, rt);
      break;
   }
   if (!ok || !emit_call_absolute(emitter, access->helper) ||
       !emit_require_success(emitter)) {
      return false;
   }
   return !access->update ||
          (emit_address(emitter, access) &&
           emit_store_gpr(emitter, (access->word >> 16) & 0x1Fu, 4));
}

/** @brief Move the value between host RAM at r5 + r4 and the context. */
static bool
emit_ram_move(wii_recomp_emitter *emitter, const wii_recomp_access *access)
{
   const unsigned rt = (access->word >> 21) & 0x1Fu;
   unsigned xo;

   switch (access->kind) {
   case 0:
      xo = access->size == 4 ? 23u              /* lwzx */
         : access->size == 1 ? 87u              /* lbzx */
         : access->sign_extend ? 343u : 279u;   /* lhax, lhzx */
      {
         const unsigned out = gpr_out(emitter, rt, 0);

         return emit_word(emitter, x_form(31, out, 5, 4, xo, false)) &&
                gpr_done(emitter, rt, out);
      }
   case 1:
      xo = access->size == 4 ? 151u             /* stwx */
         : access->size == 1 ? 215u : 407u;     /* stbx, sthx */
      {
         const unsigned source = gpr_in(emitter, rt, 0);

         return emit_word(emitter, x_form(31, source, 5, 4, xo, false));
      }
   case 3: /* the low word of the FPR */
      return emit_lwz(emitter, 0, fpr_offset(rt) + 4, 31) &&
             emit_word(emitter, x_form(31, 0, 5, 4, 151, false));
   default:
      /* lfsx, lfdx, stfsx, stfdx through host f0. */
      xo = 535u + ((uint32_t) access->fp_kind << 5);
      if (access->fp_kind >= 4) {
         return emit_d(emitter, 50, 0, 31, fpr_offset(rt)) &&
                emit_word(emitter, x_form(31, 0, 5, 4, xo, false));
      }
      return emit_word(emitter, x_form(31, 0, 5, 4, xo, false)) &&
             emit_d(emitter, 54, 0, 31, fpr_offset(rt)) &&
             /* lfs fills both paired-single slots. */
             (access->fp_kind != 0 ||
              emit_d(emitter, 54, 0, 31, ps1_offset(rt)));
   }
}

/**
 * @brief Emit one guest memory access.
 *
 * With a RAM table (its address is in host r30) the access runs inline and
 * the helper call is queued for after the block, where it costs nothing
 * unless it is taken.
 */
static bool
emit_access(wii_recomp_emitter *emitter, const wii_recomp_access *access,
            const wii_recomp_ops *ops)
{
   /* The mask keeps the page number and the bits an aligned address lacks. */
   const unsigned mask_begin = access->size == 8 ? 18u
                             : access->size == 4 ? 19u
                             : access->size == 2 ? 20u : 21u;
   wii_recomp_slow_path *slow;

   if (access->helper == 0 ||
       (access->update && ((access->word >> 16) & 0x1Fu) == 0)) {
      /* The update forms with RA=0 are invalid; the interpreter decides. */
      return false;
   }
   if (ops->ram_table == 0) {
      if (!cache_flush(emitter)) {
         return false;
      }
      emitter->cache_frozen = true;
      const bool ok = emit_fp_leave(emitter) &&
                      emit_store_pc(emitter, access->pc) &&
                      emit_address(emitter, access) &&
                      emit_access_call(emitter, access);
      emitter->cache_frozen = false;
      return ok;
   }
   if (emitter->slow_count >= WII_ARRAY_SIZE(emitter->slow)) {
      return false;
   }
   slow = &emitter->slow[emitter->slow_count];
   slow->access = *access;
   if (access->own_index) {
      slow->access.kind = 4;
      slow->access.helper = ops->execute;
      slow->access.update = false; /* the interpreter does it */
   }
   slow->fp_live = emitter->fp_live;
   slow->guard_count = 0;
   if (!emit_address(emitter, access) ||
       !emit_word(emitter, rlwinm_form(4, 5, 11, mask_begin, 29, false)) ||
       !emit_word(emitter, x_form(31, 5, 30, 5, 23, false)) ||
       !emit_word(emitter, cmpi_form(11u, 5u, 0)) ||
       !emit_bc_placeholder(emitter, 12u, 2u, &slow->branch)) {
      return false;
   }
   slow->at_branch = emitter->cache;
   if (!emit_ram_move(emitter, access) ||
       (access->update &&
        !gpr_set(emitter, (access->word >> 16) & 0x1Fu, 4))) {
      return false;
   }
   slow->at_resume = emitter->cache;
   slow->resume = emitter->count;
   emitter->slow_count++;
   return true;
}

/**
 * @brief After a slow path's call, load what the fast path would have left in
 *        the cache registers. They survive the call, so only those the fast
 *        path filled later, or the helper changed, need it.
 */
static bool
emit_cache_resume(wii_recomp_emitter *emitter,
                  const wii_recomp_slow_path *slow)
{
   const wii_recomp_access *access = &slow->access;
   const int loaded = access->kind == 0 || access->own_index
                         ? (int) ((access->word >> 21) & 0x1Fu) : -1;
   /* The interpreter does the update of its accesses itself. */
   const int updated = access->update || access->kind == 4
                          ? (int) ((access->word >> 16) & 0x1Fu) : -1;

   for (unsigned i = 0; i < WII_RECOMP_CACHE_REGS; i++) {
      const int guest = slow->at_resume.guest[i];

      if (guest >= 0 &&
          (guest != slow->at_branch.guest[i] || guest == loaded ||
           guest == updated) &&
          !emit_lwz(emitter, WII_RECOMP_CACHE_FIRST + i,
                    gpr_offset((unsigned) guest), 31)) {
         return false;
      }
   }
   return true;
}

/** @brief Emit the queued helper calls of the block's inline accesses. */
static bool
emit_slow_paths(wii_recomp_emitter *emitter)
{
   for (unsigned i = 0; i < emitter->slow_count; i++) {
      const wii_recomp_slow_path *slow = &emitter->slow[i];
      uint32_t back;

      emitter->fp_live = !slow->fp_live;
      for (unsigned g = 0; g < slow->guard_count; g++) {
         if (!patch_bc(emitter, slow->guards[g], emitter->count)) {
            return false;
         }
      }
      emitter->cache = slow->at_branch;
      emitter->cache_frozen = true;
      if (!patch_bc(emitter, slow->branch, emitter->count) ||
          !cache_flush(emitter) ||
          (slow->fp_live && !emit_fp_save(emitter)) ||
          !emit_store_pc(emitter, slow->access.pc) ||
          !emit_access_call(emitter, &slow->access) ||
          !emit_fp_enter(emitter) || /* only if it was live */
          !emit_cache_resume(emitter, slow) ||
          !wii_recomp_link_word((uint32_t) emitter->count * 4u,
                                (uint32_t) slow->resume * 4u, &back) ||
          !emit_word(emitter, back)) {
         return false;
      }
   }
   emitter->cache_frozen = false;
   return true;
}

/** @brief Emit an integer load. */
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
   if (!ops) {
      return false;
   }
   /* The load replaces the index that the load helper's path computes the new
    * base from. The inline path still has the address; the slow path leaves
    * the instruction to the interpreter, which keeps it too. */
   const bool own_index = update && indexed &&
                          ((word >> 21) & 0x1Fu) == ((word >> 11) & 0x1Fu);
   if (own_index && (ops->ram_table == 0 || ops->execute == 0)) {
      return false;
   }
   const wii_recomp_access access = {
      .word = word, .pc = pc, .helper = ops->load, .kind = 0,
      .size = (uint8_t) size, .sign_extend = sign_extend,
      .indexed = indexed, .update = update, .own_index = own_index,
   };
   return emit_access(emitter, &access, ops);
}

/** @brief Emit an integer store. */
static bool
emit_memory_store(wii_recomp_emitter *emitter,
                  uint32_t word,
                  uint32_t pc,
                  unsigned size,
                  bool indexed,
                  bool update,
                  const wii_recomp_ops *ops)
{
   if (!ops) {
      return false;
   }
   const wii_recomp_access access = {
      .word = word, .pc = pc, .helper = ops->store, .kind = 1,
      .size = (uint8_t) size, .indexed = indexed, .update = update,
   };
   return emit_access(emitter, &access, ops);
}

/**
 * @brief Emit a scalar FP load or store.
 *
 * @param kind 0 lfs, 2 lfd, 4 stfs, 6 stfd.
 */
static bool
emit_fp_memory(wii_recomp_emitter *emitter,
               uint32_t word,
               uint32_t pc,
               unsigned kind,
               bool indexed,
               bool update,
               const wii_recomp_ops *ops)
{
   if (!ops) {
      return false;
   }
   const wii_recomp_access access = {
      .word = word, .pc = pc, .helper = ops->fp, .kind = 2,
      .size = (kind & 2u) ? 8u : 4u, .fp_kind = (uint8_t) kind,
      .indexed = indexed, .update = update,
   };
   return emit_access(emitter, &access, ops);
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
      case 55:  /* lwzux */
         return emit_memory_load(emitter, word, pc, 4, false, true, true, ops);
      case 87:  /* lbzx */
         return emit_memory_load(emitter, word, pc, 1, false, true, false, ops);
      case 119: /* lbzux */
         return emit_memory_load(emitter, word, pc, 1, false, true, true, ops);
      case 151: /* stwx */
         return emit_memory_store(emitter, word, pc, 4, true, false, ops);
      case 183: /* stwux */
         return emit_memory_store(emitter, word, pc, 4, true, true, ops);
      case 215: /* stbx */
         return emit_memory_store(emitter, word, pc, 1, true, false, ops);
      case 247: /* stbux */
         return emit_memory_store(emitter, word, pc, 1, true, true, ops);
      case 279: /* lhzx */
         return emit_memory_load(emitter, word, pc, 2, false, true, false, ops);
      case 311: /* lhzux */
         return emit_memory_load(emitter, word, pc, 2, false, true, true, ops);
      case 343: /* lhax */
         return emit_memory_load(emitter, word, pc, 2, true, true, false, ops);
      case 375: /* lhaux */
         return emit_memory_load(emitter, word, pc, 2, true, true, true, ops);
      case 407: /* sthx */
         return emit_memory_store(emitter, word, pc, 2, true, false, ops);
      case 439: /* sthux */
         return emit_memory_store(emitter, word, pc, 2, true, true, ops);
      case 535: /* lfsx */
      case 567: /* lfsux */
      case 599: /* lfdx */
      case 631: /* lfdux */
      case 663: /* stfsx */
      case 695: /* stfsux */
      case 727: /* stfdx */
      case 759: /* stfdux */
         /* XO bits 6-8 select the access as opcodes 48-55; bit 5 is update. */
         return emit_fp_memory(emitter, word, pc, ((xo - 535u) >> 5) & 6u,
                               true, ((xo - 535u) & 0x20u) != 0, ops);
      case 983: { /* stfiwx */
         const wii_recomp_access access = {
            .word = word, .pc = pc, .helper = ops ? ops->store : 0,
            .kind = 3, .size = 4, .indexed = true,
         };
         return ops && emit_access(emitter, &access, ops);
      }
      default:
         return false;
      }
   case 48: /* lfs */
   case 49: /* lfsu */
   case 50: /* lfd */
   case 51: /* lfdu */
   case 52: /* stfs */
   case 53: /* stfsu */
   case 54: /* stfd */
   case 55: /* stfdu */
      return emit_fp_memory(emitter, word, pc, (opcode - 48u) & 6u, false,
                            (opcode & 1u) != 0, ops);
   default:
      return false;
   }
}

/** @brief The frame that also saves r19 (the budget) and r20-r29 (the
 *        register cache). */
static bool
emit_cache_prologue(wii_recomp_emitter *emitter, uint32_t ram_table)
{
   /* stwu r1,-64(r1); mflr r0; stw r0,68(r1); stmw r19,12(r1); mr r31,r3 */
   return emit_d(emitter, 37, 1, 1, -64) &&
          emit_word(emitter, spr_form(31, 0, 8, 339)) &&
          emit_stw(emitter, 0, 68, 1) &&
          emit_d(emitter, 47, BUDGET_REG, 1, 12) &&
          emit_mr(emitter, 31, 3) &&
          (!budget_in_register(emitter) ||
           emit_lwz(emitter, BUDGET_REG, budget_offset(), 31)) &&
          (ram_table == 0 || emit_load_constant(emitter, 30, ram_table));
}

static bool
emit_prologue(wii_recomp_emitter *emitter, uint32_t ram_table)
{
   if ((emitter->optimise & WII_RECOMP_OPT_REGS) != 0) {
      return emit_cache_prologue(emitter, ram_table);
   }
   /* stwu r1,-16(r1); mflr r0; stw r0,20(r1); stw r31,12(r1); mr r31,r3 */
   return emit_d(emitter, 37, 1, 1, -16) &&
          emit_word(emitter, spr_form(31, 0, 8, 339)) &&
          emit_stw(emitter, 0, 20, 1) &&
          emit_stw(emitter, 31, 12, 1) &&
          emit_word(emitter, x_form(31, 3, 31, 3, 444, false)) &&
          /* stw r30,8(r1); r30 = the RAM table */
          (ram_table == 0 || (emit_stw(emitter, 30, 8, 1) &&
                              emit_load_constant(emitter, 30, ram_table)));
}

static bool
emit_epilogue(wii_recomp_emitter *emitter, uint32_t ram_table)
{
   if ((emitter->optimise & WII_RECOMP_OPT_REGS) != 0) {
      /* lwz r0,68(r1); lmw r19,12(r1); mtlr r0; addi r1,r1,64; blr */
      return (!budget_in_register(emitter) ||
              emit_stw(emitter, BUDGET_REG, budget_offset(), 31)) &&
             emit_lwz(emitter, 0, 68, 1) &&
             emit_d(emitter, 46, BUDGET_REG, 1, 12) &&
             emit_word(emitter, spr_form(31, 0, 8, 467)) &&
             emit_d(emitter, 14, 1, 1, 64) &&
             emit_word(emitter, 0x4E800020u);
   }
   /* lwz r0,20(r1); lwz r31,12(r1); mtlr r0; addi r1,r1,16; blr */
   return emit_lwz(emitter, 0, 20, 1) &&
          emit_lwz(emitter, 31, 12, 1) &&
          (ram_table == 0 || emit_lwz(emitter, 30, 8, 1)) &&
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

   /* rA = 0 means the constant zero; a source register is never host r0. */
   const unsigned a = ra == 0 ? 0 : gpr_in(emitter, ra, 3);
   const unsigned out = gpr_out(emitter, rd, 0);

   return emit_d(emitter, opcode, out, a, simm) &&
          gpr_done(emitter, rd, out);
}

/** @brief Emit a logical-immediate instruction (`ori`, `oris`, `xori`, ...). */
static bool
emit_logical_immediate(wii_recomp_emitter *emitter,
                       uint32_t word,
                       unsigned opcode)
{
   const unsigned rs = (word >> 21) & 0x1Fu;
   const unsigned ra = (word >> 16) & 0x1Fu;

   const unsigned source = gpr_in(emitter, rs, 3);
   const unsigned out = gpr_out(emitter, ra, 0);

   if (!emit_d(emitter, opcode, source, out, (int32_t) (word & 0xFFFFu)) ||
       !gpr_done(emitter, ra, out)) {
      return false;
   }
   /* andi. and andis. always record. */
   return (opcode != 28u && opcode != 29u) || emit_record_cr0_of(emitter, out);
}

/** @brief Emit `mulli`. */
static bool
emit_mulli(wii_recomp_emitter *emitter, uint32_t word)
{
   const unsigned rt = (word >> 21) & 0x1Fu;
   const unsigned ra = (word >> 16) & 0x1Fu;

   const unsigned a = gpr_in(emitter, ra, 3);
   const unsigned out = gpr_out(emitter, rt, 0);

   return emit_d(emitter, 7, out, a, (int16_t) (word & 0xFFFFu)) &&
          gpr_done(emitter, rt, out);
}

/**
 * @brief Finish a result in @p out (from gpr_out()), with the CA the host
 *        instruction before it produced and, for a record form, CR0.
 */
static bool
emit_result_with_carry(wii_recomp_emitter *emitter, unsigned guest,
                       unsigned out, bool record)
{
   if (!gpr_done(emitter, guest, out) ||
       !emit_guest_carry_from_host(emitter)) {
      return false;
   }
   if (!record) {
      return true;
   }
   /* The carry copy clobbers r3 and r4, not r0 or a cache register. */
   return emit_record_cr0_of(emitter, out);
}

/**
 * @brief Emit `subfic`, `addic` or `addic.`: the host's `subfic` or `addic`
 *        computes the same CA, which is copied into the guest XER.
 */
static bool
emit_carry_immediate(wii_recomp_emitter *emitter, uint32_t word, unsigned opcode, bool record)
{
   const unsigned rt = (word >> 21) & 0x1Fu;
   const unsigned ra = (word >> 16) & 0x1Fu;

   const unsigned a = gpr_in(emitter, ra, 3);
   const unsigned out = gpr_out(emitter, rt, 0);

   return emit_d(emitter, opcode, out, a, (int16_t) (word & 0xFFFFu)) &&
          emit_result_with_carry(emitter, rt, out, record);
}

/** @brief Emit `rlwimi` and `rlwnm`, which `rlwinm` does not cover. */
static bool
emit_rotate(wii_recomp_emitter *emitter, uint32_t word)
{
   const unsigned rs = (word >> 21) & 0x1Fu;
   const unsigned ra = (word >> 16) & 0x1Fu;
   const unsigned sh = (word >> 11) & 0x1Fu; /* a register for rlwnm */
   const bool insert = (word >> 26) == 20;
   /* The same instruction on host registers. rlwimi reads its target. */
   const uint32_t fields = word & ((0x3Fu << 26) | (0x3FFu << 1));
   const unsigned source = gpr_in(emitter, rs, 3);
   const unsigned other = insert ? gpr_in(emitter, ra, 0)
                                 : gpr_in(emitter, sh, 4);
   const unsigned out = gpr_out(emitter, ra, 0);
   const uint32_t host = fields | (source << 21) | (out << 16) |
                         ((insert ? sh : other) << 11);

   return emit_word(emitter, host) &&
          gpr_done(emitter, ra, out) &&
          ((word & 1u) == 0 || emit_record_cr0_of(emitter, out));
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

   const unsigned source = gpr_in(emitter, rs, 3);
   const unsigned out = gpr_out(emitter, ra, 0);

   if (!emit_word(emitter, rlwinm_form(source, out, sh, mb, me, false)) ||
       !gpr_done(emitter, ra, out)) {
      return false;
   }
   return (word & 1u) == 0 || emit_record_cr0_of(emitter, out);
}

/** @brief Emit `srawi`. */
static bool
emit_srawi(wii_recomp_emitter *emitter, uint32_t word)
{
   const unsigned rs = (word >> 21) & 0x1Fu;
   const unsigned ra = (word >> 16) & 0x1Fu;
   const unsigned sh = (word >> 11) & 0x1Fu;

   const unsigned source = gpr_in(emitter, rs, 3);
   const unsigned out = gpr_out(emitter, ra, 0);

   return emit_word(emitter, srawi_form(source, out, sh, false)) &&
          emit_result_with_carry(emitter, ra, out, (word & 1u) != 0);
}

/** @brief Emit `mfspr`/`mtspr` for XER, LR and CTR; other SPRs return false. */
static bool
emit_spr(wii_recomp_emitter *emitter, uint32_t word, bool to_spr)
{
   const unsigned rt = (word >> 21) & 0x1Fu;
   const unsigned spr = ((word >> 16) & 0x1Fu) | (((word >> 11) & 0x1Fu) << 5);
   int offset;

   switch (spr) {
   case 1u:
      offset = xer_offset();
      break;
   case 8u:
      offset = lr_offset();
      break;
   case 9u:
      offset = ctr_offset();
      break;
   default:
      return false;
   }
   if (to_spr) {
      const unsigned source = gpr_in(emitter, rt, 0);

      return emit_stw(emitter, source, offset, 31);
   }
   const unsigned out = gpr_out(emitter, rt, 0);

   return emit_lwz(emitter, out, offset, 31) && gpr_done(emitter, rt, out);
}

/** @brief Emit an opcode-31 integer ALU instruction. */
static bool
emit_opcode31(wii_recomp_emitter *emitter, uint32_t word)
{
   const unsigned xo = (word >> 1) & 0x3FFu;
   const unsigned rt = (word >> 21) & 0x1Fu;
   const unsigned ra = (word >> 16) & 0x1Fu;
   const unsigned rb = (word >> 11) & 0x1Fu;
   const bool record = (word & 1u) != 0;

   switch (xo) {
   case 0:     /* cmp */
   case 19:    /* mfcr */
   case 32:    /* cmpl */
   case 144:   /* mtcrf */
   case 339:   /* mfspr */
   case 467:   /* mtspr */
      if (record) {
         return false; /* invalid forms; let the interpreter decide */
      }
      break;
   default:
      break;
   }

   switch (xo) {
   case 246:   /* dcbtst */
   case 278:   /* dcbt */
   case 470:   /* dcbi */
   case 598:   /* sync */
   case 854:   /* eieio */
      /* No data cache and no reordering to see: nothing to emit. */
      return !record;
   case 339:   /* mfspr */
      return emit_spr(emitter, word, false);
   case 467:   /* mtspr */
      return emit_spr(emitter, word, true);
   case 0:     /* cmp */
      return emit_compare(emitter, word, false, false);
   case 19:    /* mfcr */
      return emit_mfcr(emitter, word);
   case 32:    /* cmpl */
      return emit_compare(emitter, word, false, true);
   case 144:   /* mtcrf */
      return emit_mtcrf(emitter, word);
   case 8:     /* subfc */
   case 10:    /* addc */
   case 11:    /* mulhwu */
   case 40:    /* subf */
   case 75:    /* mulhw */
   case 235:   /* mullw */
   case 266:   /* add */ {
      const unsigned a = gpr_in(emitter, ra, 3);
      const unsigned b = gpr_in(emitter, rb, 4);
      const unsigned out = gpr_out(emitter, rt, 0);

      if (!emit_word(emitter, x_form(31, out, a, b, xo, false))) {
         return false;
      }
      if (xo == 8u || xo == 10u) {
         return emit_result_with_carry(emitter, rt, out, record);
      }
      return gpr_done(emitter, rt, out) &&
             (!record || emit_record_cr0_of(emitter, out));
   }
   case 136:   /* subfe */
   case 138:   /* adde */
   case 200:   /* subfze */
   case 202:   /* addze */
   case 232:   /* subfme */
   case 234:   /* addme */ {
      const bool two = xo < 200u;
      const unsigned a = gpr_in(emitter, ra, 3);
      const unsigned b = two ? gpr_in(emitter, rb, 4) : 0;
      const unsigned out = gpr_out(emitter, rt, 0);

      return emit_host_carry_from_guest(emitter) &&
             emit_word(emitter, x_form(31, out, a, b, xo, false)) &&
             emit_result_with_carry(emitter, rt, out, record);
   }
   case 24:    /* slw */
   case 28:    /* and */
   case 60:    /* andc */
   case 124:   /* nor */
   case 284:   /* eqv */
   case 316:   /* xor */
   case 412:   /* orc */
   case 444:   /* or: rA,rS,rB, so the result register is RA and the source is RS */
   case 476:   /* nand */
   case 536:   /* srw */
   case 792:   /* sraw */ {
      const unsigned s = gpr_in(emitter, rt, 3);
      const unsigned b = gpr_in(emitter, rb, 4);
      const unsigned out = gpr_out(emitter, ra, 0);

      if (!emit_word(emitter, x_form(31, s, out, b, xo, false))) {
         return false;
      }
      if (xo == 792u) {
         return emit_result_with_carry(emitter, ra, out, record);
      }
      return gpr_done(emitter, ra, out) &&
             (!record || emit_record_cr0_of(emitter, out));
   }
   case 26:    /* cntlzw */
   case 922:   /* extsh */
   case 954:   /* extsb */ {
      const unsigned s = gpr_in(emitter, rt, 3);
      const unsigned out = gpr_out(emitter, ra, 0);

      return emit_word(emitter, x_form(31, s, out, 0, xo, false)) &&
             gpr_done(emitter, ra, out) &&
             (!record || emit_record_cr0_of(emitter, out));
   }
   case 104:   /* neg */ {
      const unsigned a = gpr_in(emitter, ra, 3);
      const unsigned out = gpr_out(emitter, rt, 0);

      return emit_word(emitter, x_form(31, out, a, 0, 104, false)) &&
             gpr_done(emitter, rt, out) &&
             (!record || emit_record_cr0_of(emitter, out));
   }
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

   if (opcode >= 32u && opcode <= 55u) {
      return emit_memory(emitter, word, pc, ops);
   }

   switch (opcode) {
   case 7:     /* mulli */
      return emit_mulli(emitter, word);
   case 8:     /* subfic */
   case 12:    /* addic */
      return emit_carry_immediate(emitter, word, opcode, false);
   case 13:    /* addic. */
      return emit_carry_immediate(emitter, word, 12, true);
   case 10:    /* cmpli */
   case 11:    /* cmpi */
      return emit_compare(emitter, word, true, opcode == 10u);
   case 14:    /* addi */
      return emit_add_immediate(emitter, word, 14);
   case 15:    /* addis */
      return emit_add_immediate(emitter, word, 15);
   case 20:    /* rlwimi */
   case 23:    /* rlwnm */
      return emit_rotate(emitter, word);
   case 21:    /* rlwinm */
      return emit_rlwinm(emitter, word);
   case 24:    /* ori */
   case 25:    /* oris */
   case 26:    /* xori */
   case 27:    /* xoris */
   case 28:    /* andi. */
   case 29:    /* andis. */
      return emit_logical_immediate(emitter, word, opcode);
   case 31:
      switch ((word >> 1) & 0x3FFu) {
      case 23:  /* lwzx */
      case 55:  /* lwzux */
      case 87:  /* lbzx */
      case 119: /* lbzux */
      case 151: /* stwx */
      case 183: /* stwux */
      case 215: /* stbx */
      case 247: /* stbux */
      case 279: /* lhzx */
      case 311: /* lhzux */
      case 343: /* lhax */
      case 375: /* lhaux */
      case 407: /* sthx */
      case 439: /* sthux */
      case 535: /* lfsx */
      case 567: /* lfsux */
      case 599: /* lfdx */
      case 631: /* lfdux */
      case 663: /* stfsx */
      case 695: /* stfsux */
      case 727: /* stfdx */
      case 759: /* stfdux */
      case 983: /* stfiwx */
         return emit_memory(emitter, word, pc, ops);
      default:
         break;
      }
      if (((word >> 1) & 0x3FFu) == 824u) { /* srawi */
         return emit_srawi(emitter, word);
      }
      return emit_opcode31(emitter, word);
   case 4:
      return emit_paired_arithmetic(emitter, word) ||
             emit_quantized(emitter, word, pc, ops);
   case 56: /* psq_l */
   case 57: /* psq_lu */
   case 60: /* psq_st */
   case 61: /* psq_stu */
      return emit_quantized(emitter, word, pc, ops);
   case 59:
   case 63:
      return emit_fp_arithmetic(emitter, word);
   case 19:
      /* isync: a store into code is noticed at its icbi, which ends the
       * block. */
      return word == 0x4C00012Cu;
   default:
      /* Branches are emitted by the block end; opcode 19 also holds the CR
       * logical operations, which have no native form here. */
      return false;
   }
}

/**
 * @brief Call wii_recomp_execute for one instruction.
 *
 * A non-final call checks the result and leaves the block through the
 * epilogue when the instruction did not fall through; a final call (the
 * block's last instruction, usually a branch) returns with whatever PC the
 * interpreter set.
 */
static bool
emit_execute(wii_recomp_emitter *emitter,
             uint32_t word,
             uint32_t pc,
             const wii_recomp_ops *ops,
             bool final)
{
   if (!ops || ops->execute == 0) {
      return false;
   }
   if (!emit_mr(emitter, 3, 31) ||
       !emit_load_constant(emitter, 4, pc) ||
       !emit_load_constant(emitter, 5, word) ||
       !emit_call_absolute(emitter, ops->execute)) {
      return false;
   }
   return final || emit_require_success(emitter);
}

/**
 * @brief Whether the native form of @p word keeps the register cache right:
 *        straight-line code (but for emit_access() and emit_quantized(),
 *        which record the cache for their slow paths) that reaches guest GPRs
 *        through the primitives. Anything else starts with an empty cache.
 */
static bool
cache_aware(uint32_t word)
{
   const unsigned opcode = word >> 26;

   return opcode == 4 || opcode == 7 || opcode == 8 || (opcode >= 10 && opcode <= 15) ||
          opcode == 20 || opcode == 21 || (opcode >= 23 && opcode <= 29) ||
          (opcode >= 31 && opcode <= 57) || (opcode >= 59 && opcode <= 61) ||
          opcode == 63;
}

/**
 * @brief Leave the block before its first floating-point instruction when
 *        MSR[FP] is clear: the interpreter then takes the exception.
 *
 * Once per block is enough. Whatever changes MSR ends the block, or leaves it.
 */
static bool
emit_fp_check(wii_recomp_emitter *emitter, uint32_t word, uint32_t pc,
              const wii_recomp_ops *ops)
{
   if (!ops || ops->execute == 0) {
      return true; /* no way to take it */
   }
   if (emitter->slow_count >= WII_ARRAY_SIZE(emitter->slow)) {
      return false;
   }
   wii_recomp_slow_path *slow = &emitter->slow[emitter->slow_count];

   memset(slow, 0, sizeof(*slow));
   slow->access.kind = 4;
   slow->access.helper = ops->execute;
   slow->access.word = word;
   slow->access.pc = pc;
   slow->fp_live = emitter->fp_live;
   if (!emit_lwz(emitter, 0, (int) offsetof(wii_cpu, msr), 31) ||
       !emit_d(emitter, 28, 0, 0, (int32_t) WII_MSR_FP) || /* andi. r0,r0,FP */
       !emit_bc_placeholder(emitter, 12u, 2u, &slow->branch)) {
      return false;
   }
   slow->at_branch = emitter->cache;
   slow->at_resume = emitter->cache;
   slow->resume = emitter->count; /* never used: the call reports the exit */
   emitter->slow_count++;
   return true;
}

/** @brief Emit one instruction natively, or as an interpreter call. */
static bool
emit_one(wii_recomp_emitter *emitter,
         uint32_t word,
         uint32_t pc,
         const wii_recomp_ops *ops)
{
   if (!cache_aware(word) && !cache_flush(emitter)) {
      return false;
   }

   const size_t mark = emitter->count;
   const unsigned fixups = emitter->exit_fixup_count;
   const unsigned slow = emitter->slow_count;
   const bool live = emitter->fp_live;
   const wii_recomp_cache cache = emitter->cache;

   if (emit_instruction(emitter, word, pc, ops)) {
      if (!cache_aware(word)) {
         emitter->cr0_field = -1; /* it may branch internally */
      }
      emitter->native_count++;
      return true;
   }
   if (emitter->overflow) {
      return false;
   }
   emitter->count = mark;
   emitter->exit_fixup_count = fixups;
   emitter->slow_count = slow;
   emitter->fp_live = live;
   emitter->cache = cache;
   emitter->cache_frozen = false;
   emitter->cr0_field = -1;
   if (!emit_fp_leave(emitter) || !cache_flush(emitter) ||
       !emit_execute(emitter, word, pc, ops, false)) {
      return false;
   }
   emitter->helper_count++;
   return true;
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

/** @brief Emit the native exit for a block that ends in a branch. */
static bool
emit_native_end(wii_recomp_emitter *emitter, const wii_recomp_block *block)
{
   const uint32_t last = block->words[block->count - 1];

   switch (block->end) {
   case WII_RECOMP_END_BRANCH:
      if ((last >> 26) != 18 || !block->target_known) {
         return false;
      }
      if ((last & 1u) != 0 && !emit_store_lr(emitter, block->next_pc)) {
         return false;
      }
      return emit_chain_exit(emitter, block->target);
   case WII_RECOMP_END_CONDITIONAL:
      return (last >> 26) == 16 && block->target_known &&
             emit_conditional_end(emitter, block, last);
   case WII_RECOMP_END_RETURN:
   case WII_RECOMP_END_INDIRECT:
      return emit_indirect_end(emitter, block, last);
   default:
      /* Block-ending system instructions: only the interpreter call handles
       * them. */
      return false;
   }
}

bool
wii_recomp_emit_block(wii_recomp_emitter *emitter,
                      const wii_recomp_block *block,
                      const wii_recomp_ops *ops)
{
   const size_t start = emitter ? emitter->count : 0;
   const unsigned start_fixups = emitter ? emitter->exit_fixup_count : 0;
   const uint32_t ram_table = ops ? ops->ram_table : 0;
   bool last_is_exit;
   unsigned body;

   if (!emitter || !block || !emitter->code || block->count == 0) {
      return false;
   }
   emitter->failed_index = 0;
   emitter->native_count = 0;
   emitter->helper_count = 0;
   emitter->chain_entry = 0;
   emitter->exit_count = 0;
   emitter->slow_count = 0;
   emitter->fp_live = false;
   emitter->native_fp = ops ? ops->native_fp : 0;
   emitter->optimise = ops ? ops->optimise : 0;
   emitter->jump_table = ops ? ops->jump_table : 0;
   cache_clear(&emitter->cache);
   memset(emitter->cache_used, 0, sizeof(emitter->cache_used));
   emitter->cache_clock = 0;
   emitter->cache_frozen = false;
   emitter->cr0_field = -1;

   switch (block->end) {
   case WII_RECOMP_END_LIMIT:
   case WII_RECOMP_END_EXTERNAL:
   case WII_RECOMP_END_UNREADABLE:
   case WII_RECOMP_END_IDLE:
      last_is_exit = false;
      break;
   case WII_RECOMP_END_BRANCH:
   case WII_RECOMP_END_CONDITIONAL:
   case WII_RECOMP_END_RETURN:
   case WII_RECOMP_END_INDIRECT:
   case WII_RECOMP_END_SYSTEM:
      last_is_exit = true;
      break;
   default:
      return false;
   }
   body = last_is_exit ? block->count - 1u : block->count;

   if (!emit_prologue(emitter, ram_table)) {
      goto fail;
   }
   emitter->chain_entry = emitter->count - start;
   if (!emit_block_entry(emitter, block->count)) {
      goto fail;
   }

   bool fp_checked = false;
   for (unsigned i = 0; i < body; i++) {
      if (!fp_checked && wii_cpu_uses_fpu(block->words[i])) {
         fp_checked = true;
         if (!emit_fp_check(emitter, block->words[i],
                            block->start_pc + (uint32_t) i * 4u, ops)) {
            emitter->failed_index = i;
            goto fail;
         }
      }
      if (!emit_one(emitter, block->words[i],
                    block->start_pc + (uint32_t) i * 4u, ops)) {
         emitter->failed_index = i;
         goto fail;
      }
   }

   /* The exits below branch, and the next block starts with nothing cached. */
   if (!emit_fp_leave(emitter) || !cache_flush(emitter)) {
      emitter->failed_index = body;
      goto fail;
   }
   if (last_is_exit) {
      const uint32_t last = block->words[body];
      const uint32_t last_pc = block->start_pc + body * 4u;
      const size_t mark = emitter->count;
      const unsigned fixups = emitter->exit_fixup_count;
      const unsigned exits = emitter->exit_count;

      emitter->failed_index = body;
      if (emit_native_end(emitter, block)) {
         emitter->native_count++;
      } else {
         if (emitter->overflow) {
            goto fail;
         }
         emitter->count = mark;
         emitter->exit_fixup_count = fixups;
         emitter->exit_count = exits;
         if (!emit_execute(emitter, last, last_pc, ops, true)) {
            goto fail;
         }
         emitter->helper_count++;
      }
   } else if (!emit_chain_exit(emitter, block->next_pc)) {
      emitter->failed_index = block->count;
      goto fail;
   }

   {
      const size_t epilogue_index = emitter->count;

      if (!emit_epilogue(emitter, ram_table) || !emit_slow_paths(emitter)) {
         emitter->failed_index = block->count;
         goto fail;
      }
      for (unsigned i = start_fixups; i < emitter->exit_fixup_count; i++) {
         if (!patch_bc(emitter, emitter->exit_fixups[i], epilogue_index)) {
            goto fail;
         }
      }
   }

   if (emitter->overflow) {
      goto fail;
   }
   return true;

fail:
   emitter->count = start;
   emitter->exit_fixup_count = start_fixups;
   emitter->native_count = 0;
   emitter->helper_count = 0;
   emitter->exit_count = 0;
   return false;
}

bool
wii_recomp_link_word(uint32_t slot, uint32_t target, uint32_t *word)
{
   const int64_t displacement = (int64_t) target - (int64_t) slot;

   if (!word || (displacement & 3) != 0 ||
       displacement < -0x2000000 || displacement > 0x1FFFFFC) {
      return false;
   }
   *word = 0x48000000u | ((uint32_t) displacement & 0x03FFFFFCu);
   return true;
}

bool
wii_recomp_is_native(uint32_t instruction)
{
   /* The helper and table addresses only have to be nonzero. */
   static const wii_recomp_ops ops = {
      0x01000000u, 0x01000100u, 0x01000300u, 0x01000200u, 0x01000400u,
      WII_RECOMP_NATIVE_FP | WII_RECOMP_NATIVE_PS, 0, 0 };
   uint32_t code[128];
   wii_recomp_emitter emitter;
   wii_recomp_block block;

   memset(&block, 0, sizeof(block));
   block.start_pc = 0x80000000u;
   block.count = 1;
   block.words[0] = instruction;
   block.kinds[0] = (uint8_t) wii_recomp_classify(instruction);
   block.next_pc = block.start_pc + 4u;
   block.end = WII_RECOMP_END_LIMIT;
   if (block.kinds[0] == WII_RECOMP_KIND_BRANCH) {
      const unsigned opcode = instruction >> 26;
      block.target_known =
         wii_recomp_branch_target(instruction, block.start_pc, &block.target);
      if (opcode == 18) {
         block.end = WII_RECOMP_END_BRANCH;
      } else if (opcode == 16) {
         block.end = WII_RECOMP_END_CONDITIONAL;
      } else {
         block.end = is_blr(instruction) ? WII_RECOMP_END_RETURN
                                         : WII_RECOMP_END_INDIRECT;
      }
   }

   wii_recomp_emitter_init(&emitter, code, WII_ARRAY_SIZE(code));
   return wii_recomp_emit_block(&emitter, &block, &ops) &&
          emitter.native_count == 1;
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
   emitter->failed_index = 0;
   emitter->native_count = 0;
   emitter->helper_count = 0;
   emitter->run_counter = 0;
   emitter->slow_count = 0;
   emitter->fp_live = false;
   emitter->native_fp = 0;
   emitter->optimise = 0;
   cache_clear(&emitter->cache);
   emitter->cache_frozen = false;
   emitter->cr0_field = -1;
   emitter->chain_entry = 0;
   emitter->exit_count = 0;
}
