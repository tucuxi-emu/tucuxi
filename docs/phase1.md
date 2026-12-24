# Phase 1 — host-side VM and interpreter

Status: complete, 2026-12-11. The sections below describe the phase as it was
planned; the VM has grown well past them.
Parent: `docs/cpu-side.md`

## Goal

Implementation status: the memory model, DOL/ELF loaders, boot info and the
integer interpreter are in `cpu/`; the test suite passes and a devkitPPC guest
program runs from both DOL and ELF. Floating point, paired singles, the virtual
supervisor ([phase 2](phase2.md)), IOS ([phase 3](phase3.md)) and a recompiler
([ADR 0009](decisions/0009-same-isa-block-recompiler.md)) came later.
[`cpu/README.md`](../cpu/README.md) describes what is there now.

Prove the guest-memory model and a working interpreter on macOS before any of it
touches a Wii U. Phase 1 is deliberately host-only: fast edit/run loops, ordinary
debuggers, no console reboots.

Exit criteria:

1. `cpu/` builds with the host compiler and its test suite passes.
2. A DOL and an ELF produced by devkitPPC load into the guest address space.
3. A hand-written Wii program executes to a known result and halts.
4. Memory aliasing (cached/uncached), bounds and MMIO hooks are covered by tests.

## Non-goals

No floating point, no exceptions/interrupts, no IOS, no threads, no GX, no
performance work. Those are later phases; Phase 1 must not grow into them.

## Layout

```
cpu/
  CMakeLists.txt
  README.md
  include/wii/
    types.h          fixed-width guest types, endian helpers
    memory.h         guest address space and MMIO interface
    dol.h            DOL/ELF loader
    cpu.h            interpreter state and step API
  src/
    memory.c
    dol.c
    cpu.c
  tools/
    run_guest.c      load a DOL/ELF, run, print state
  tests/
    test_main.c      tiny assertion runner
    test_memory.c
    test_loader.c
    test_cpu.c
    guest/           devkitPPC test programs + build script
```

## Guest memory model

The host implementation uses two flat buffers, one per RAM bank. The Wii U
implementation maps pages instead (`lib/source/memory.c`) and keeps the same
interface.

| Guest range | Size | Backing |
|---|---|---|
| 0x80000000–0x817FFFFF | 24 MiB | `mem1`, offset `addr - 0x80000000` |
| 0xC0000000–0xC17FFFFF | 24 MiB | `mem1`, offset `addr - 0xC0000000` |
| 0x90000000–0x93FFFFFF | 64 MiB | `mem2`, offset `addr - 0x90000000` |
| 0xD0000000–0xD3FFFFFF | 64 MiB | `mem2`, offset `addr - 0xD0000000` |
| 0xCC000000–0xCC007FFF | 32 KiB | MMIO callback (Broadway) |
| 0xCD000000–0xCD007FFF | 32 KiB | MMIO callback (Hollywood/IPC) |

Everything else is invalid and produces a guest fault. Guest memory is stored in
**big-endian** byte order; the accessors convert to host order. On a big-endian
host (the Wii U) the conversion compiles away.

The MMIO interface is a callback:

```c
typedef bool (*wii_mmio_fn)(void *ctx, uint32_t addr, int size,
                            bool write, uint32_t *value);
```

Reads return a value, writes consume one. A `false` return means the access
faults (since phase 2, as a DSI).

## CPU state and interpreter

```c
typedef struct wii_cpu {
    uint32_t gpr[32];
    uint32_t pc, lr, ctr, cr, xer;
    bool halted;
    wii_halt_reason halt_reason;
} wii_cpu;
```

Phase 1 instruction set, enough for the test programs and for early libogc
bring-up:

- arithmetic: `addi`, `addis`, `add`, `addic`, `subf`, `neg`, `mullw`, `divw`
- logical: `ori`, `oris`, `and`, `andc`, `or`, `xor`, `nor`, `rlwinm`, `slwi`,
  `srwi`, `srawi`
- compare: `cmpwi`, `cmplwi`, `cmpw`, `cmplw`
- branch: `b`, `bl`, `bc`, `bclr`, `blr`, `bcctr`
- SPR: `mflr`, `mtlr`, `mfctr`, `mtctr`, `mfcr`
- memory: `lwz`, `lbz`, `lhz`, `lha`, `stw`, `stb`, `sth`, `lwzu`, `stwu`,
  `lmw`, `stmw`
- system: `sc` halts with a distinct reason; `tw` traps; `nop`/`ori r0,r0,0`

Unimplemented opcodes halt with `WII_HALT_UNIMPLEMENTED` and report the PC, so
the test harness fails loudly instead of executing nonsense.

`sc` was the Phase 1 exit hook. Now only an `sc` with `WII_SC_EXIT_MARKER` in
r0, or one the guest has no handler for, ends a run; others are system calls.

## Loaders

DOL: parse the 0x100-byte header, validate every section against the guest map,
copy sections, zero BSS, return the entry point.

ELF: accept 32-bit big-endian `ET_EXEC` with `PT_LOAD` segments; copy by
physical address, zero `p_memsz > p_filesz`, return `e_entry`. This is also what
lets us test with raw devkitPPC output before converting to DOL.

Both loaders reject addresses outside MEM1/MEM2; a real boot loader would need
to handle hardware-register sections, but test binaries should not have them.

## Low-memory boot info

Provide `wii_vm_init_boot_info` filling the fields games read early:

- 0x80000000 game ID, 0x80000018 Wii magic `0x5D1C9EA3`
- 0x80000020 boot magic `0x0D15EA5E`, 0x80000028 physical MEM1 size
- 0x800000F8 bus clock, 0x800000FC core clock (729 MHz values)
- 0x80003100+ memory bounds and arena values matching our layout

The loader may override the game ID from a caller-supplied value.

## Host test harness

`tests/test_main.c` is a small runner: each test registers a function, failures
print file/line and set the exit status. No external framework.

Test coverage:

- every alias reads/writes the same backing bytes;
- out-of-range accesses fault;
- MMIO read/write callbacks receive the right address/size and can fault;
- DOL header parse, section copy, BSS zero;
- ELF segment copy;
- interpreter: arithmetic, carry, CR updates, branches, LR/CTR, load/store,
  `stwu` stack frame, `lmw/stmw`, `sc` halt, unimplemented opcode reporting;
- end-to-end: load the guest test DOL, run, check result word.

## Guest test program

`tests/guest/start.S` is assembled and linked at `0x80003100` with devkitPPC.
It writes a known result into MEM1 and halts with `sc`. `build.sh` runs the
container toolchain and produces both ELF and DOL via `elf2dol`; the tests use
the DOL and the `run_guest` tool uses whichever is passed.

## Build

Host: CMake, C99, `-Wall -Wextra -Werror`, no dependencies.

```
cmake -S cpu -B cpu/build
cmake --build cpu/build
ctest --test-dir cpu/build --output-on-failure
```

Guest programs: `cpu/tests/guest/build.sh` (pinned devkitPro container).

## Risks

- Endianness bugs are easy to hide; tests use asymmetric byte patterns so a
  missing swap fails immediately.
- DOL headers in the wild can be malformed; the loader validates before copying.
- The interpreter will grow; keep opcode implementations small and table-driven
  where possible, with per-instruction tests.
