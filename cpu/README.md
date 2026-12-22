# wii_cpu — Phase 1 host VM

Portable C implementation of the guest memory model, DOL/ELF loaders and an
interpreter for integer and basic floating-point code. It builds and runs on
macOS today; the Wii U port replaces the flat memory buffers with mapped pages
but keeps the interfaces.

Plan and scope: `docs/phase1.md`. Larger design: `docs/cpu-side.md`.

## Status

Implemented:

- guest memory map with cached/uncached aliases and MMIO hooks;
- DOL and ELF loaders with validation;
- low-memory boot info (`wii_init_boot_info`);
- interpreter for the integer subset listed in `docs/phase1.md`, plus basic
  double/single arithmetic, fused multiply-add, unary operations, compares,
  float-to-integer conversion and FPSCR status;
- virtual supervisor state, guest exceptions and external/decrementer delivery;
- asynchronous IOS IPC with a minimal `/dev/es` implementation;
- the GamePad's mapping onto a Wii Remote with a Nunchuk (`wii/pad_map.h`) and
  the settings file that changes it (`wii/config.h`);
- a four-slot WPAD input model and an internal `/dev/wpad` vIOS probe;
- DSP readiness registers used by early libogc startup;
- host test suite and a `run_guest` tool;
- a devkitPPC guest smoke test that loads as DOL and ELF and writes a known word.

Not implemented: complete floating-point exception/trap behavior, most IOS
services, guest thread scheduling, GX translation, dynamic binary translation
and retail game boot.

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

Low physical aliases for MEM1 (`0x00000000`) and MEM2 (`0x10000000`) are also
available for early boot code.

Guest memory is stored big-endian. Accessors convert to host order; on a
big-endian host (Wii U) the conversion compiles away.

## Interpreter notes

The interpreter is intentionally small and table-free: one `switch`, helpers for
CR/CA and effective addresses. Unsupported opcodes halt with
`WII_HALT_UNIMPLEMENTED` and leave `last_instruction` for diagnosis, rather than
executing garbage.

By default `sc` is a test-harness halt hook. With guest mode enabled and the
halt override disabled, it enters the guest syscall vector instead.

## Next

1. Complete FPU exception behavior and exact reciprocal estimates.
2. MMIO device models beyond IPC/DSP readiness, especially SI/EXI and VI/AI.
3. More IOS services and the libogc boot path.
4. Dynamic binary translation after the interpreter coverage is trustworthy.
