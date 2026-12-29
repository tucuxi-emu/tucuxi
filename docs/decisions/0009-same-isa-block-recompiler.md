# ADR 0009 — A same-ISA block recompiler for guest code

Date: 2026-12-14
Status: proposed; implemented, and used by the release packages. The Wii U codegen
probe (`tools/wiiuprogs/codegen_probe`) answered its hardware question on
2026-12-14 (see below).

## Context

The interpreter runs `gx_cpu_bench` at about 42 MIPS on an x86 host and
3.98 MIPS on a retail Wii U, roughly 310 Wii U cycles per guest instruction
(`docs/todos.md`). M2's exit criterion is 60 fps on `gx_cpu_bench`, at least
32 MIPS, with the interpreter's checksum. An interpreter cannot close that gap
by tuning alone.

Broadway (Wii) and Espresso (Wii U) are both 750CL-derived cores. They share
the integer, floating-point and paired-single instruction encodings, so a guest
instruction usually means the same thing to the host core. What differs is
everything around the core:

- the guest owns supervisor state that a Cafe OS app does not (ADR 0001);
- guest memory is packed into the app's mappable window behind a segment table;
- MMIO and faults must become guest exceptions, never host crashes;
- the guest expects a decrementer and timebase driven by its own clock;
- the app runs in user mode, so BATs and the guest's exception vectors are
  emulated, not installed.

The interpreter remains the reference implementation and the fallback for
everything this recompiler does not handle. It is not removed when the
recompiler lands.

## Decision

Implement a dynamic binary translator (DBT) that compiles guest basic blocks
into Espresso machine code at run time. The points below are the plan of
2026-12-14, with notes on some later changes; the sections after them describe what
was built. In particular, blocks have no generations (point 2): the whole cache is
dropped when it is full.

1. **Front end (portable).** Discover guest blocks and classify each
   instruction (`cpu/include/wii/recomp.h`, `cpu/src/recomp.c`). A block is a
   run of translatable integer instructions ending at a branch, the block
   limit, or the first instruction the integer translator does not support.
   Untranslatable instructions are excluded from the block; the dispatcher
   runs one interpreter step and resumes translation after it. This keeps
   fallback correct without interpreting whole blocks.
2. **Block cache.** A hash table keyed by guest start PC holds block headers:
   guest range, generation counter, emitted code pointer and link metadata.
   The emitted code lives in the Wii U codegen area obtained through
   `OSGetCodegenVirtAddrRange`/`OSCodegenCopy` (exact API and permissions are
   the subject of the codegen probe). Blocks are invalidated by generation;
   the table is fixed-size and evicts the oldest generation, never the block
   being executed.
3. **Entry and exit ABI.** A translated block is called as
   `void (*)(wii_cpu *cpu)`. Host `r31` holds the `wii_cpu` pointer; the
   dispatcher saves the host callee-saved registers and LR around the call.
   Guest GPRs, CR, LR, CTR, XER, MSR and SPRs live in the context at block
   boundaries. The block returns to the dispatcher on every exit; direct
   chaining between blocks is a later optimisation, added behind the same
   boundary checks.
4. **Register mapping, staged.** The first executable slice keeps guest GPRs
   in `cpu->gpr[]` and uses host scratch registers for each operation. That is
   slower than a pinned mapping but easy to verify, and it already removes
   fetch/decode/dispatch. Once the differential tests pass, pin guest
   `r14..r30` to host `r14..r30` (nonvolatile across helper calls) and keep
   host `r31` as the context pointer. Guest `r0..r13` and `r31` stay in the
   context. The mapping is an emitter detail, not part of the front-end API.
5. **Memory accesses.** A guest access is translated inline when the segment
   table can prove it is RAM: `host = base[(address >> 28) & 0xF] +
   (address & 0x0FFFFFFF)`, with a size and segment bound check. Anything else
   (unmapped page, MMIO window, invalid segment) calls a helper that performs
   the existing `wii_mem_read`/`wii_mem_write` dispatch and may raise a guest
   DSI. Generated code never dereferences an address it has not translated
   and bounds-checked.
   Implemented (2026-12-21) with a table of 8 MiB pages instead of 16
   segments: MEM1 is 24 MiB, so whole pages need no bound check, and the
   index includes the address bits that are zero in an aligned access, so
   unaligned accesses find an empty entry and take the helper. One load, one
   compare and one branch replace the call. The helper calls stand after the
   block's epilogue, out of the way of the usual path.
6. **Branches and fallback.** Direct branches to the same block become host
   branches. `blr`, `bclr`, `bctr` and `bcctr` read the guest LR/CTR from the
   context. A branch that leaves the block writes the guest PC and returns to
   the dispatcher. Calls (`bl`) set the guest LR to the guest return address,
   not the host LR.
7. **Interrupts, decrementer and timebase.** The dispatcher checks external
   interrupts and decrementer delivery before entering a block. A block
   advances `tb` and `dec` by its instruction count when it exits, so the
   timing granularity becomes one block (at most 64 instructions) instead of
   one instruction. This is an accepted approximation for M2; if a title
   depends on exact decrementer placement, the emitter can add a check at
   backward branches later. Differential tests run both engines with the same
   timing policy.
8. **Precise exceptions.** Before any helper call or guest-faulting
   instruction, the emitter records the guest PC in the context. A helper that
   raises an exception sets `halt`, `srr0`, `dar`/`dsisr` and returns a status
   word; the block returns immediately and the dispatcher resumes at the
   guest vector. No guest fault may escape as a host fault.
9. **Self-modifying code.** *(Built differently: stores are not checked. As on a
   Wii, new code counts from `icbi` or a flash invalidate. The CPU reports
   invalidated lines that have blocks (`wii/code_map.h`), and if the code there
   changed, every block is dropped. Blocks are read through the instruction
   cache, since a loader may erase itself while it runs.)* A translated block records its guest range. Every
   translated store checks whether the target range overlaps a cached block;
   if it does, the overlapping blocks are invalidated before the store
   retires. `dcbi` and `icbi` invalidate conservatively, and the code cache is
   flushed after code is written. The store check is a helper call in the
   first slice and can be inlined once profiling shows it matters.
10. **Testing.** *(Built differently: whole runs are compared on the host with
    `WII_RECOMP_SIM=1`, and single blocks and operations on the console with
    `recomp_probe` and `fp_probe`; `vm_test` has no differential mode.)* The front end, encoders and cache policy are host-tested.
    On Wii U, `vm_test` gains a differential mode that starts two CPUs from
    the same state, runs one with the interpreter and one with the
    recompiler, and compares GPRs, FPRs, CR, PC, LR, CTR, XER and touched
    memory at every block boundary. The corpus is every fixture in
    `tools/wiiprogs` plus `gx_cpu_bench`; the benchmark checksum
    `0xB5FEFF78` and the M2 frame-rate target gate the switch from
    interpreter to recompiler.
11. **Staging.** (a) portable front end and tests; (b) codegen probe on
    hardware; (c) integer ALU and branch emission without memory; (d) memory,
    helpers and exceptions; (e) block cache, chaining and the benchmark;
    (f) floating point and paired-single. The recompiler stays behind a
    switch until (e) passes on hardware.

### Stage status (2026-12-14)

Written while the work was under way, with some later additions. All stages now
run on a Wii U; what remains is in the [to-do list](../todos.md).

- (a) Front end: done and host-tested (`cpu/src/recomp.c`).
- (b) Codegen: answered on one retail console; the RW/RX path works and
  `OSCodegenCopy` does not.
- (c) Emitter: implemented for the non-record integer ALU set, `b`, `bl` and
  `blr` (`cpu/src/recomp_emit.c`). The host tests run the emitted words
  through the interpreter as a host CPU and compare guest state;
  `tools/wiiuprogs/recomp_probe` ran on a retail Wii U (2026-12-14): 32
  emitted words, zero GPR mismatches against the interpreter, correct guest
  PC and status 0.
- (d) Memory, helpers and exceptions: common integer loads and stores,
  including update and indexed forms, call fault-aware helpers; a fault keeps
  the guest PC and exits to the epilogue. `recomp_probe` gains a memory block.
  Compare/CR and conditional branches are also implemented and host-tested in
  the stage-c emitter.
- (e) Block cache and dispatcher: started. `vm_recomp` compiles on first use,
  caches by guest PC and calls blocks. Blocks chain (2026-12-16): a direct
  exit (branch, conditional branch, fall-through) jumps to the next block's
  chain entry once both are compiled, while `cpu->recomp_budget` lasts. Each
  block subtracts its length on entry; the dispatcher sets the budget to at
  most 1024 instructions and never past the decrementer, so the device
  tick, interrupts and the decrementer still run between chains, and time
  advances by what the chain charged. Block-ending system instructions
  return to the dispatcher. Blocks count
  their own runs, so the dispatcher keeps no per-block statistics. There is
  no invalidation yet. A 1,000,000-iteration integer loop
  measures interpreted and recompiled throughput on hardware. `vm_test` can
  run its guest through the dispatcher with interpreter fallback, a
  block-boundary device tick and block-granular decrementer accounting.
- (f) Floating point and paired singles: started (2026-12-14). Blocks no
  longer end at an instruction without a native form. The interpreter's
  decode and execute half is now `wii_cpu_execute`, and the emitter calls it
  through `wii_recomp_execute` for every such instruction: floating point,
  paired singles, `adde` and similar, CR logic, indirect branches
  and block-ending system instructions. Those instructions keep the
  interpreter's exact semantics (including its FPSCR model) while running
  inside a block, without the per-instruction tick, fetch and dispatch.
  Record forms, `andi.`/`andis.` and `mfspr`/`mtspr` for XER, LR and CTR are
  now native, and since 2026-12-21 the other integer forms too, except divisions.
  (The forms that read the guest's carry, `adde`, `addze` and the like, followed
  in 0.4.0.) So are
  `subfic` and the scalar FP loads and stores (`lfs`,
  `lfd`, `stfs`, `stfd` with their update and indexed forms): the block
  computes the address and applies the update, and `wii_recomp_fp` does the
  access through `wii_cpu_fp_memory`, the interpreter's own conversion code,
  so `lfs` still fills both paired-single slots and `stfs` rounds as the
  interpreter does. Scalar arithmetic, moves, conversions and compares are
  native since 2026-12-21 (see "Floating point" below).

### Coverage counters

`vm_recomp` counts where guest instructions ran (native code, the
interpreter helper inside a block, or a dispatcher interpreter step, with
the reason) and which operations most often ran outside native code.
`vm_test` writes them to `sd:/vm_test.txt` as `recomp`, `recomp_helper` and
`recomp_interp` lines. On the host, `WII_RECOMP_STATS=1 run_guest <dol>`
estimates the same split from an interpreter run. For `gx_cpu_bench` the
estimate (2026-12-14) was 85.0% native, 15.0% helper, 0% interpreted, with
the helper share almost all floating point: `lfs`, `fmadds`, `fmuls`,
`stfsu`, `fadds`, `lfsu`, `fmadd`, then `subfic` and `fmr`.

The hardware run (2026-12-16) matched it: 85.00% native, 684 dispatcher
steps (all interrupt or decrementer delivery), 1,327 blocks in 330 KB, and
`gx_cpu_bench` at 12.89 MIPS and 24.45 fps, against 3.98 MIPS and 7.45 fps
for the interpreter alone. With native FP loads and stores and `subfic`, the
host estimate is 92.94% native; the rest is FP arithmetic (`fmadds`,
`fmuls`, `fadds`, `fmr`, `fmadd`, `fadd`, `fsub`, `fdiv`) and a long tail.
That build ran at 13.75 MIPS and 26.07 fps on hardware.

`WII_RECOMP_SIM=1 run_guest` runs a whole guest through the emitted blocks
on the host. With chaining, `gx_cpu_bench` completes with the right
checksum in 176,504 dispatches instead of 43.6 million block calls, about
247 blocks per dispatch. On hardware (2026-12-16) the chaining build ran
`gx_cpu_bench` at 22.39 MIPS and 42.47 fps (176,499 dispatches, checksum
`0xB5FEFF78`), 5.6 times the interpreter alone, and `recomp_probe`'s
integer loop at 169.2 MIPS against 7.4 MIPS interpreted.

Since 2026-12-21 a block caches guest GPRs in host r20-r29 and keeps the chain
budget in r19. The context is complete at every helper call, fault and block
exit, and each slow path records which registers are cached where it leaves and
where it returns. `wii_recomp_ops.optimise` turns each shortcut off, and
`WII_RECOMP_OPT` does so in `run_guest`. The contract for new emitter code is at
the top of `recomp_emit.c`.

Since 2026-12-22 chains also go through `bclr` and `bcctr`
(`WII_RECOMP_OPT_JUMPS`). The exit looks the target up in a direct-mapped
table of 4096 guest addresses and chain entries, and returns to the dispatcher
when it is not there or the budget is gone. The dispatcher writes a block's slot
each time it runs the block, and a cache flush empties the table. In the host
simulator Flappy Wii's gameplay makes 11 times fewer dispatches (4.88M to 0.44M
in 300M instructions) and Tetwiis 3 times fewer, with the same number of frames
drawn. The chain budget went from 2048 to 1024 for this: devices tick between
chains, and once chains regularly ran to 2048 instructions, polling guests
waited longer (OpenHCL drew 7% fewer frames per instruction).

The dispatcher still calls the tick before each chain, but vIOS runs only when
`wii_ios_tick_due()`: a deadline, pending work, a register access (not the
gather pipe), host input, a change of MSR[RI], or a cap of 100 us of guest
time. A device that gains a new kind of work must add it to
`wii_ios_tick_deadline()` or call `wii_ios_tick_touch()`.

Stores to the GX pipe (0xCC008000) are recognised by the C store helpers
(`wii/pipe.h`) and appended to the capture; blocks do not append inline. The
profiler counts them with the block that made them.

### Floating point

Scalar FP arithmetic, `fsel`, the moves, `frsp`, `fctiw`/`fctiwz`, the
compares and `stfiwx` run on the host FPU, on host f0-f3. The Wii U's FPU is
Broadway's, so where the two differ the host is right and the interpreter's C
model is not (it computes singles as doubles and rounds twice, for example).

The first instruction that needs the FPSCR loads the guest's into the host's,
and the guest's status then accumulates there. Before any call into C, and at
the end of the block, it is stored back and the host gets the mode C code runs
with (NI and RN, read when the block is compiled). Instructions between two FP
operations that make no call leave it in place, so a run of arithmetic pays
once.

A guest that sets an FPSCR exception enable (VE, OE, UE, ZE, XE) expects a
program exception, which native code cannot raise for it. The instruction that
sets the first one ends its block, and the dispatcher drops all blocks and
compiles without native FP for the rest of the run (`fp_traps=1` in
`vm_test.txt`).

Paired singles run the same way since 2026-12-21. A pair is moved with two
`lfd` and `ps_merge00`, and back with `stfd`, `ps_merge11` and `stfd`, so no
host GQR is touched. `psq_l` and `psq_st` read the guest's GQR when they run:
floats in aligned RAM become `lfs`/`stfs`, and everything else (integer types,
MMIO, the GX pipe) goes to the interpreter. `WII_RECOMP_NATIVE_PS` turns this
on; it needs a host with HID2[PSE] set, as Wii U apps have (`fp_probe`,
2026-12-22). `fres`, `frsqrte`, `ps_res`, `ps_rsqrte`, `ps_cmp*` and the record
forms stay on the helper.

`tools/wiiuprogs/fp_probe` compares every native operation with the
interpreter on hardware over a corpus of operands, all rounding modes and both
NI settings. On a retail Wii U (2026-12-21) every operation ran and C code's
FPSCR mode was kept. `fsel`, `fmr`, `fneg`, `fabs`, `fnabs` and the CR results
of `fcmpu`/`fcmpo` matched in every case. The arithmetic and conversions
differed in part; the examples in the report trace to the interpreter:

- it ignores the guest's rounding mode and NI bit (C code on the Wii U runs
  with NI set, so denormals became zero there);
- singles are rounded twice, and `fmuls` and the fused forms do not round
  the C operand to 25 bits first, as this FPU does (1/3 times 1 gives
  0x3EAAAAAA, not 0x3EAAAAAB);
- `fnmadd` and `fnmsub` negate a NaN, NaN operands of the fused forms are
  taken in the wrong order, and `fctiw` of a NaN gives 0, not 0x80000000;
- FX, FR and FI are not modelled.

The report holds counts and one example for each operation and NI setting,
not every difference.

## Codegen probe result (2026-12-14)

`tools/wiiuprogs/codegen_probe` ran on a retail Wii U under Aroma. The
report (`sd:/codegen_probe.txt`) was:

| Fact | Value |
|---|---|
| Codegen area | `0x01800000`, 32 MiB |
| Codegen core / current core | 1 / 1 |
| `OSCodegenCopy` | returned FALSE |
| RW write, then RX switch | both succeeded |
| Generated `addi r3,r3,1; blr` called with 41 | returned 42 |
| Probe status | 0 |

The prerequisite is met: a homebrew app gets a 32 MiB codegen area on the
core that runs the app, can switch it between writable and executable, and
can execute generated PowerPC code. The path that works is explicit:
`OSSwitchSecCodeGenMode(CODEGEN_RW_)`, copy the instructions,
`DCFlushRange`, `OSSwitchSecCodeGenMode(CODEGEN_R_X)`, `ICInvalidateRange`,
then call.

`OSCodegenCopy` failing is unexpected and should be investigated separately:
its header mentions a cos.xml permission bit, and wut's wrapper may need one
that the RW/RX functions do not. The recompiler will use the working path and
does not depend on `OSCodegenCopy`.

Caveat: one console, one Aroma/firmware combination. The PR should record the
firmware and Aroma versions with the report.

## Codegen core and the guest thread

Codegen is only usable from `OSGetCodegenCore()`, which was core 1 on the
probe console. ADR 0007 puts the guest on core 2. When the recompiler is
enabled, `vm_test` therefore starts the guest thread on the codegen core
instead; the interpreter layout is unchanged. This has a real cost: the guest
then shares core 1 with GX2 and ProcUI, so a recompiler measurement includes
that contention. A future layout could compile and execute on the codegen
core while keeping the guest scheduler elsewhere only if the hardware allows
it; the probe does not.

The guest thread never sleeps, so nothing below its priority on core 1 runs
while it does. The shader compile thread (ADR 0007 puts it on core 1, below
the main thread) therefore moves to core 2, idle in this layout. Left on
core 1 it never started, and the main thread hung at exit waiting for it,
freezing the console (found on a retail Wii U, 2026-12-17).

## Alternatives considered

- **Tune the interpreter only.** The measured 3.98 MIPS is already a
  straightforward switch interpreter; removing the remaining overhead cannot
  reach the roughly 32 MIPS M2 needs.
- **Threaded bytecode interpreter.** Two to three times faster at best, still
  far short of the target, and it loses the same-ISA copy advantage.
- **Translate to C and compile at run time.** There is no C compiler on the
  console, and an ahead-of-time cache would require identifying and compiling
  each binary before it runs, which conflicts with unmodified retail binaries.
- **Static recompilation and relocation.** Rewriting every absolute address
  needs heuristics that silently corrupt data, and self-modifying code defeats
  it (ADR 0001 already rejected this for translation).
- **Host-side x86 JIT.** Irrelevant: the target is the console's Espresso.

## Consequences

- Two execution engines must stay behaviourally identical; the differential
  harness is mandatory, not optional, and the interpreter stays in the tree.
- The recompiler needs a fixed code cache (about 1–4 MB) plus a block table,
  both allocated at VM start, not in the hot path.
- Guest timing becomes block-granular. This is a deliberate, documented
  divergence from the interpreter and from real hardware until finer checks
  are added.
- Debugging gets harder: a bad block can execute arbitrary native code. The
  in-app debug server (`docs/cpu-side.md` §8.5) and a "recompile off" switch
  are prerequisites for hardware bring-up.
- The codegen area is available on the one console tested (32 MiB at
  `0x01800000`, core 1) through the RW/RX path. Other consoles, firmware
  versions and Aroma configurations may behave differently; the probe must be
  rerun on any new target before relying on it.
- The portable front end is useful even before codegen works: it validates
  block boundaries and classification against the interpreter, and it is the
  input to any future emitter.
