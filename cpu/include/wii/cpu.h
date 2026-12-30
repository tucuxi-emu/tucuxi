/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file cpu.h
 * @brief Guest PowerPC interpreter.
 *
 * @defgroup wii_cpu CPU
 * @{
 *
 * The interpreter implements the bring-up instruction subset, virtual
 * supervisor state and guest exception delivery. Unsupported opcodes halt with
 * @ref WII_HALT_UNIMPLEMENTED in harness mode, or raise a guest program
 * exception in guest mode.
 */

#pragma once

#include "wii/code_map.h"
#include "wii/memory.h"
#include "wii/irq.h"
#include "wii/profile.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief MSR external-interrupt enable bit. */
#define WII_MSR_EE (1u << 15)
/** Power management: the CPU naps until an interrupt. */
#define WII_MSR_POW (1u << 18)
/** @brief MSR problem state: set for a user-mode program. */
#define WII_MSR_PR (1u << 14)
/** @brief MSR floating point available: without it every floating-point
 *         instruction takes the exception at 0x800. */
#define WII_MSR_FP (1u << 13)
/** @brief MSR floating-point exception mode 0 (MSR bit 20). */
#define WII_MSR_FE0 (1u << 11)
/** @brief MSR floating-point exception mode 1 (MSR bit 23). */
#define WII_MSR_FE1 (1u << 8)
/** @brief MSR recoverable-exception bit; clear while an exception is active. */
#define WII_MSR_RI (1u << 1)
/** @brief DSISR bit set when a translation for the access was not found. */
/** @brief HID0 instruction cache enable. */
#define WII_HID0_ICE (1u << 15)
/** @brief HID0 instruction cache flash invalidate; clears itself. */
#define WII_HID0_ICFI (1u << 11)

/** @name Instruction cache geometry (750CL: 32 KB, 8-way, 32-byte lines)
 *  @{ */
#define WII_ICACHE_SETS 128u
#define WII_ICACHE_WAYS 8u
#define WII_ICACHE_LINE_WORDS 8u
/** @} */

/**
 * @brief Broadway's L1 instruction cache.
 *
 * Fetches go through it while HID0[ICE] is set, except from the uncached
 * mirror (0xC0000000 and up). Stores do not reach it: code written to memory
 * runs only after `icbi`, a flash invalidate (HID0[ICFI]) or an eviction,
 * as on hardware. Lines are tagged with the physical address.
 */
typedef struct wii_icache
{
   /** Physical line address of each way, with bit 0 set when valid. */
   uint32_t tag[WII_ICACHE_SETS][WII_ICACHE_WAYS];
   /** Cached instruction words. */
   uint32_t data[WII_ICACHE_SETS][WII_ICACHE_WAYS][WII_ICACHE_LINE_WORDS];
   /** Pseudo-LRU tree of each set: seven bits, each naming the older half. */
   uint8_t plru[WII_ICACHE_SETS];
   /** Tag of the line fetched last, for the same-line fast path. */
   uint32_t last_tag;
   /** Data of that line, or NULL. */
   const uint32_t *last_data;
} wii_icache;

#define WII_DSISR_NOT_FOUND (1u << 30)
/** @brief DSISR bit set for a store-side data storage interrupt. */
#define WII_DSISR_STORE (1u << 25)

/** @brief Why the interpreter stopped. */
typedef enum wii_halt_reason
{
   /** Still running. */
   WII_HALT_NONE = 0,
   /** Guest executed `sc`; Phase 1 treats this as exit. */
   WII_HALT_SC,
   /** Guest executed a trap instruction. */
   WII_HALT_TRAP,
   /** Opcode not implemented yet; see ::wii_cpu.last_instruction. */
   WII_HALT_UNIMPLEMENTED,
   /** Load, store or fetch hit an unmapped address. */
   WII_HALT_MEMORY_FAULT,
   /** ::wii_cpu_run exhausted its step budget. */
   WII_HALT_STEP_LIMIT,
   /** Invalid operation such as division by zero or a bad entry point. */
   WII_HALT_INVALID_INSTRUCTION,
} wii_halt_reason;

/** @brief Guest CPU state. */
typedef struct wii_cpu
{
   /** Guest address space; not owned. */
   wii_memory *memory;
   /** General-purpose registers r0..r31. */
   uint32_t gpr[32];
   /** Floating-point registers f0..f31 (stored as doubles); also the first
    *  paired-single slot (ps0). */
   double fpr[32];
   /** Second paired-single slot (ps1) of f0..f31. */
   double ps1[32];
   /** Floating-point status and control register. */
   uint32_t fpscr;
   /** Program counter. */
   uint32_t pc;
   /** Link register. */
   uint32_t lr;
   /** Count register. */
   uint32_t ctr;
   /** Condition register. */
   uint32_t cr;
   /** Fixed-point exception register; only CA/SO are used in Phase 1. */
   uint32_t xer;
   /** Machine state register. */
   uint32_t msr;
   /** Save/restore register 0 (exception return address). */
   uint32_t srr0;
   /** Save/restore register 1 (exception MSR snapshot). */
   uint32_t srr1;
   /** Data storage interrupt status. */
   uint32_t dsisr;
   /** Data address register. */
   uint32_t dar;
   /** Decrementer; counts timebase ticks. */
   uint32_t dec;
   /** A zero decrementer is waiting for MSR[EE] to allow delivery. */
   bool dec_pending;
   /** Virtual timebase: one tick per ::WII_CPU_INSTRUCTIONS_PER_TICK
    *  instructions. */
   uint64_t tb;
   /** Optional interrupt controller. */
   wii_irq *irq;
   /** Optional safe-point callback, e.g. IOS completion publishing. */
   void (*tick)(void *ctx);
   /** Context for ::tick. */
   void *tick_ctx;
   /** Optional idle hook, see wii_cpu_set_idle(). */
   uint64_t (*idle)(void *ctx);
   /** Context for ::idle. */
   void *idle_ctx;
   /** Times the guest idled and the timebase was moved forward. */
   uint64_t idle_skips;
   /** Timebase ticks skipped while idle, in total. */
   uint64_t idle_ticks;
   /** True while the guest is inside an external-interrupt handler. */
   bool in_irq;
   /** True if sc halts instead of raising a guest syscall. */
   bool sc_halts;
   /** With sc_halts: halt only at an exit `sc` (see wii_cpu_set_sc_exit()). */
   bool sc_exit_only;
   /** Reservation flag for lwarx/stwcx. */
   bool reservation;
   /** Guest address associated with ::reservation. */
   uint32_t reservation_address;
   /** Number of guest exceptions delivered. */
   uint32_t exception_count;
   /** PC of the first guest exception. */
   uint32_t first_exception_pc;
   /** Vector of the first guest exception. */
   uint32_t first_exception_vector;
   /** Number of instructions rejected as unimplemented while in guest mode. */
   uint32_t unsupported_count;
   /** PC of the most recent unimplemented instruction. */
   uint32_t last_unsupported_pc;
   /** Instruction word at ::last_unsupported_pc. */
   uint32_t last_unsupported_instruction;
   /** Segment registers, stored but not used for translation yet. */
   uint32_t sr[16];
   /** SPRG0..3 storage. */
   uint32_t sprg[4];
   /** HID/GQR/L2CR and related high SPR storage. */
   uint32_t spr_high[0x40];
   /** Guest BAT registers, stored but not yet used for translation. */
   uint32_t ibat[8][2];
   /** Guest data BAT registers. */
   uint32_t dbat[8][2];
   /** When true, faults become guest exceptions instead of halts. */
   bool guest_mode;
   /** Instructions executed since initialisation. */
   uint64_t instructions;
   /** Last fetched instruction, for diagnostics. */
   uint32_t last_instruction;
   /** Recompiler only: instructions left before chained blocks must return
    *  to the dispatcher. Each block subtracts its length on entry. */
   int32_t recomp_budget;
   /** Current halt state. */
   wii_halt_reason halt;
   /** Instructions run since the timebase last ticked, below
    *  ::WII_CPU_INSTRUCTIONS_PER_TICK. */
   uint32_t tb_phase;
   /** What this CPU's thread is doing, for a profiler on another core. */
   wii_profile_mark mark;
   /** Recompiled code to check when the guest invalidates its cache, or
    *  NULL; not owned. Set after wii_cpu_init(). */
   wii_code_map *code_map;
   /** L1 instruction cache. Last, so the recompiler's field offsets stay
    *  small. */
   wii_icache icache;
} wii_cpu;

/**
 * @brief Read an instruction as the CPU would fetch it now.
 *
 * With the instruction cache on, a cached line answers even if memory has
 * changed since. A line that is not cached is read from memory and not added.
 *
 * @return false if @p pc cannot be read.
 */
bool
wii_cpu_peek_instruction(const wii_cpu *cpu, uint32_t pc, uint32_t *instruction);

/**
 * @brief Cache the lines of @p count instructions at @p pc, as running them
 *        does. For a recompiler, whose blocks do not fetch.
 */
void
wii_cpu_cache_instructions(wii_cpu *cpu, uint32_t pc, unsigned count);

/**
 * @brief Initialise a CPU at a guest entry point.
 *
 * @param cpu    CPU object to initialise.
 * @param memory Guest address space; must outlive the CPU.
 * @param entry  Guest entry point.
 */
void
wii_cpu_init(wii_cpu *cpu, wii_memory *memory, uint32_t entry);

/**
 * @brief Enable or disable guest exception delivery.
 *
 * Phase 1 tests run with guest mode off: `sc`, traps and memory faults halt.
 * Guest mode turns them into exceptions at the Wii vector base 0x80000000 and
 * makes `sc` a syscall. `rfi` is available in both modes.
 *
 * @param cpu   CPU to configure.
 * @param guest True to deliver guest exceptions.
 */
void
wii_cpu_set_guest_mode(wii_cpu *cpu, bool guest);

/** @brief Override whether `sc` halts even in guest mode (test harness). */
void
wii_cpu_set_sc_halt(wii_cpu *cpu, bool halt);

/** @brief r0 value that makes an `sc` a test program's exit ("TUCX"). */
#define WII_SC_EXIT_MARKER 0x54554358u

/**
 * @brief Halt only at an exit `sc`; deliver every other `sc` to the guest.
 *
 * An exit `sc` is one with r0 = ::WII_SC_EXIT_MARKER, or one the guest has
 * no handler for (the word at the system call vector, 0x80000C00, is still
 * 0). The repository's test programs end that way; real software uses `sc`
 * as libogc's and the SDK's hardware sync and needs it delivered.
 * wii_cpu_set_sc_halt() turns the mode off again.
 *
 * @param cpu CPU to configure; guest mode must be on for delivery.
 */
void
wii_cpu_set_sc_exit(wii_cpu *cpu);

/** @brief Attach an interrupt controller for external IRQ delivery. */
void
wii_cpu_attach_irq(wii_cpu *cpu, wii_irq *irq);

/**
 * @brief Install a safe-point callback.
 *
 * The callback runs once per instruction, before IRQ delivery. IOS uses it to
 * publish completed replies without running on another thread.
 */
void
wii_cpu_set_tick(wii_cpu *cpu, void (*tick)(void *ctx), void *ctx);

/**
 * @brief Instructions the CPU runs per timebase tick.
 *
 * Broadway's timebase (and decrementer) counts at a quarter of the 243 MHz
 * bus, once per 12 cycles of the 729 MHz core. The interpreter runs one
 * instruction per step and models no cycles, so it takes 8 instructions per
 * tick, a typical rate for SDK code (about 0.7 instructions per cycle). A
 * ratio of 1 gave the guest a twelfth of the CPU time hardware has between
 * timer and video events; titles with millisecond alarms then spent all of
 * it in interrupts.
 */
#define WII_CPU_INSTRUCTIONS_PER_TICK 8u

/**
 * @brief Account for @p instructions run: advance the timebase by whole
 *        ticks, and in guest mode count the decrementer down with it,
 *        marking its exception pending when it reaches 0.
 *
 * The interpreter calls this once per step; the recompiler once per run of
 * blocks.
 */
void
wii_cpu_advance(wii_cpu *cpu, uint32_t instructions);

/**
 * @brief Instructions left before the decrementer reaches 0, at least 1;
 *        UINT32_MAX when it is not counting (0, or outside guest mode).
 *
 * The recompiler limits a run of blocks to this, so the exception is taken
 * no later than at block granularity.
 */
uint32_t
wii_cpu_instructions_to_decrementer(const wii_cpu *cpu);

/** @brief The most timebase ticks one idle skip moves forward: one 60 Hz
 *         field at Broadway's 60.75 MHz timebase. */
#define WII_CPU_IDLE_MAX_SKIP 1012500u

/**
 * @brief Install an idle hook, so time a guest spends waiting is skipped.
 *
 * The timebase advances with the instructions run, so a guest waiting for
 * an interrupt in a branch-to-self loop (`b .`, libogc's idle thread) spends
 * ::WII_CPU_INSTRUCTIONS_PER_TICK real instructions per tick. When the CPU executes `b .` in guest mode with
 * MSR[EE] set, nothing can change until an interrupt, so it asks @p idle for
 * the timebase at which a device next raises one on its own (the VI's next
 * retrace) and moves the timebase, and the decrementer with it, straight
 * there. The jump stops one tick short of the decrementer reaching zero, so
 * its exception is taken on the same timebase as without skipping, and is at
 * most ::WII_CPU_IDLE_MAX_SKIP. The SDK's polling idle loop
 * (wii_cpu_idle_poll_loop()) skips the same way when its branch is about to
 * go round again, and so does an `mtmsr` that sets MSR[POW], the nap of newer
 * libogc's idle thread. Devices that act in the tick (IOS replies,
 * Bluetooth, the GPU) have already run by then: anything they raised was
 * delivered before the branch.
 *
 * @param cpu  CPU.
 * @param idle Returns the timebase of the next device event, or UINT64_MAX
 *             for none; NULL disables skipping.
 * @param ctx  Passed to @p idle.
 */
void
wii_cpu_set_idle(wii_cpu *cpu, uint64_t (*idle)(void *ctx), void *ctx);

/**
 * @brief Whether three instruction words are a polling idle loop.
 *
 * The SDK waits for its scheduler in a loop that loads a word an interrupt
 * handler sets, compares it with 0 and branches back to the load while it is
 * unchanged: `lwz rD, d(rA); cmpwi rD, 0; beq -8` (also `lbz`/`lhz`,
 * `cmplwi`, and `bne` to wait for a word to clear). The load must not change
 * its own address register (rA != rD), the compare must test the loaded
 * register, and the branch must test that field's EQ bit without linking.
 * The interpreter skips such a loop like `b .` when its word is in RAM and
 * external interrupts are on; the recompiler leaves it to the interpreter.
 *
 * @param words The load, the compare and the branch, in order.
 */
bool
wii_cpu_idle_poll_loop(const uint32_t words[3]);

/**
 * @brief Read guest memory with the CPU's fault rules.
 *
 * Unlike @ref wii_mem_read, a fault is delivered as a guest exception in guest
 * mode (using the current ::wii_cpu.pc as SRR0) or as
 * ::WII_HALT_MEMORY_FAULT in harness mode. Generated code stores the guest PC
 * before calling a helper, so the fault is precise.
 *
 * @param cpu     CPU whose memory and fault state are used.
 * @param address Guest address.
 * @param size    Access size in bytes (1, 2 or 4).
 * @param[out] value Receives the value in host order.
 *
 * @return true on success, false after a guest fault.
 */
bool
wii_cpu_read_memory(wii_cpu *cpu,
                    uint32_t address,
                    unsigned size,
                    uint32_t *value);

/**
 * @brief Write guest memory with the CPU's fault rules.
 *
 * @param cpu     CPU whose memory and fault state are used.
 * @param address Guest address.
 * @param size    Access size in bytes (1, 2 or 4).
 * @param value   Value in host order.
 *
 * @return true on success, false after a guest fault.
 */
bool
wii_cpu_write_memory(wii_cpu *cpu,
                     uint32_t address,
                     unsigned size,
                     uint32_t value);

/**
 * @brief Floating-point load or store with the interpreter's conversions.
 *
 * The data half of `lfs`, `lfd`, `stfs` and `stfd` and their update and
 * indexed forms: `lfs` converts the single to double and writes both
 * paired-single slots, `stfs` rounds the double to single, and the double
 * forms copy the bits. Faults follow @ref wii_cpu_read_memory. The update of
 * RA is left to the caller.
 *
 * @param cpu     CPU whose memory and FPRs are used.
 * @param kind    Primary opcode minus 48; bit 0 (the update form) is
 *                ignored: 0 lfs, 2 lfd, 4 stfs, 6 stfd.
 * @param fr      FPR number.
 * @param address Guest address.
 *
 * @return true on success, false after a guest fault or a bad argument.
 */
bool
wii_cpu_fp_memory(wii_cpu *cpu, unsigned kind, unsigned fr, uint32_t address);

/**
 * @brief Execute exactly one instruction.
 *
 * @param cpu CPU to step.
 *
 * @return The current halt state; ::WII_HALT_NONE if still running.
 */
wii_halt_reason
wii_cpu_step(wii_cpu *cpu);

/**
 * @brief wii_cpu_step() for a recompiler at an address without a block.
 *
 * At a polling idle loop (wii_cpu_idle_poll_loop()) this runs the whole loop
 * once, so that its branch can skip the idle time. With blocks for the rest
 * of the loop, the interpreter would never see that branch.
 *
 * @return Instructions run: 3 at such a loop unless something interrupts it,
 *         otherwise 1. ::wii_cpu::halt says whether the guest stopped.
 */
unsigned
wii_cpu_step_unblocked(wii_cpu *cpu);

/**
 * @brief Execute one already-fetched instruction at `cpu->pc`.
 *
 * This is the decode and execute half of @ref wii_cpu_step, without the
 * per-instruction work around it: no device tick, no interrupt or
 * decrementer delivery, no timebase or decrementer advance, no fetch and no
 * change to `cpu->instructions`. The recompiler calls it for instructions it
 * does not emit natively, so they keep exactly the interpreter's semantics,
 * and it accounts for time itself at block granularity.
 *
 * On return `cpu->pc` is the next instruction: `pc + 4`, unless the
 * instruction branched or raised a guest exception.
 *
 * @param cpu         CPU whose `pc` is the address of @p instruction.
 * @param instruction The instruction word at `cpu->pc`, in host order.
 *
 * @return The current halt state; ::WII_HALT_NONE if still running.
 */
wii_halt_reason
wii_cpu_execute(wii_cpu *cpu, uint32_t instruction);

/**
 * @brief wii_cpu_execute() for a `psq_l`, `psq_st` or one of their variants
 *        in RAM or the locked cache, without the interpreter's decoding.
 *
 * @param cpu         CPU whose `pc` is the address of @p instruction.
 * @param instruction Any instruction word.
 *
 * @return true if it ran and `pc` is past it. false with nothing changed if
 *         it is another instruction, floating point is off or the address is
 *         elsewhere: wii_cpu_execute() then does it, faults included.
 */
bool
wii_cpu_quantized(wii_cpu *cpu, uint32_t instruction);

/** @brief Whether an instruction needs MSR[FP]: all that touch an FPR or the
 *         FPSCR, paired singles and their loads and stores included. */
bool
wii_cpu_uses_fpu(uint32_t instruction);

/**
 * @brief Execute until a halt condition or the step budget is exhausted.
 *
 * @param cpu       CPU to run.
 * @param max_steps Maximum instructions to execute.
 *
 * @return The halt reason; ::WII_HALT_STEP_LIMIT if the budget ran out.
 */
wii_halt_reason
wii_cpu_run(wii_cpu *cpu, uint64_t max_steps);

/**
 * @brief Human-readable name for a halt reason.
 *
 * @param reason Halt reason.
 *
 * @return Static string; never NULL.
 */
const char *
wii_halt_reason_name(wii_halt_reason reason);

#ifdef __cplusplus
}
#endif

/** @} */
