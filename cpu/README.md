# wii_cpu — Phase 1 host VM

Portable C implementation of the guest memory model, DOL/ELF loaders and an
integer interpreter. It builds and runs on macOS today; the Wii U port replaces
the flat memory buffers with mapped pages but keeps the interfaces.

Plan and scope: `docs/phase1.md`. Larger design: `docs/cpu-side.md`.

## Status

Implemented:

- guest memory map with cached/uncached aliases and MMIO hooks;
- DOL and ELF loaders with validation;
- low-memory boot info (`wii_init_boot_info`);
- interpreter for the integer subset listed in `docs/phase1.md`;
- host test suite and a `run_guest` tool;
- a devkitPPC guest smoke test that loads as DOL and ELF and writes a known word.

Not implemented: floating point, exceptions/interrupts, virtual supervisor,
IOS, threads, GX, performance.

## Build and test

```sh
cmake -S cpu -B cpu/build
cmake --build cpu/build
ctest --test-dir cpu/build --output-on-failure
```

No dependencies beyond a C99 compiler and CMake.

## Run a guest

```sh
cpu/build/run_guest cpu/tests/guest/start.dol 100 0x80001000
```

The guest fixture writes 42 to `0x80001000` and halts with `sc`. Build it with
the pinned devkitPro container:

```sh
cpu/tests/guest/build.sh
```

## Memory map

| Guest range | Backing |
|---|---|
| 0x80000000 + 24 MiB | MEM1, cached |
| 0xC0000000 + 24 MiB | MEM1, uncached alias |
| 0x90000000 + 64 MiB | MEM2, cached |
| 0xD0000000 + 64 MiB | MEM2, uncached alias |
| 0xCC000000 + 32 KiB | Broadway MMIO hook |
| 0xCD000000 + 32 KiB | Hollywood MMIO hook |
| 0xCD800000 + 16 B | IPC registers |

Guest memory is stored big-endian. Accessors convert to host order; on a
big-endian host (Wii U) the conversion compiles away.

## Interpreter notes

The interpreter is intentionally small and table-free: one `switch`, helpers for
CR/CA and effective addresses. Unsupported opcodes halt with
`WII_HALT_UNIMPLEMENTED` and leave `last_instruction` for diagnosis, rather than
executing garbage.

`sc` is the Phase 1 halt hook. Phase 2 turns it into a syscall entry.

## Next

1. Floating point and paired-single (games use them early).
2. Virtual supervisor: SPRs, BATs, exceptions, decrementer.
3. MMIO device models: IPC first, then VI/AI.
4. Wii U port of the memory backend (`OSMapMemory` pages).
