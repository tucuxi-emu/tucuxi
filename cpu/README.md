# cpu — the portable VM

The part of Tucuxi that does not depend on the Wii U: guest memory, loaders, the
CPU, emulated IOS services and devices, in C99. It builds and runs on Linux and
macOS. The Wii U build compiles the same sources (`tucuxi_wii` in
[`lib/`](../lib/README.md)) and supplies mapped guest memory.

Status and open work: [`docs/todos.md`](../docs/todos.md). Design:
[`docs/cpu-side.md`](../docs/cpu-side.md) and the
[ADRs](../docs/decisions/README.md).

## What is here

| Part | Sources in `src/` |
|---|---|
| Guest memory map, MMIO hooks, boot information, DOL and ELF loaders | `memory.c`, `boot.c`, `dol.c` |
| Interpreter: integer, floating point, paired singles, supervisor model, instruction cache, locked cache | `cpu.c`, `fpu_estimate.c` |
| Block recompiler: block discovery, PowerPC emitter, memory helpers | `recomp.c`, `recomp_emit.c`, `recomp_mem.c`, `recomp_names.c` |
| IOS: the IPC mailbox, ES, FS, DI, SDIO, STM, sockets, the Bluetooth dongle's USB device | `ios.c` |
| Storage behind it: NAND folder, SYSCONF, SD card folder, disc image | `nand.c`, `nand_host.c`, `sysconf.c`, `sd.c`, `di.c` |
| Sockets on the host | `net.c` |
| Wii Remote: input model, Bluetooth controller, virtual remote with Nunchuk, GamePad mapping | `wpad.c`, `bt.c`, `bt_remote.c`, `pad_map.c` |
| Devices: interrupts, video interface, serial interface, audio interface, DSP with its AX, ASND and AESND programs, GX (with `gxToGx2/`) | `irq.c`, `vi.c`, `si.c`, `ai.c`, `dsp.c`, `ax.c`, `dsp_mixer.c`, `gpu.c` |
| A priority queue, tested but not used yet | `pqueue.c` |
| For the hosts: sound buffering and stretching, homebrew `meta.xml` and launch requests, settings, profile counts | `audio_ring.c`, `audio_stretch.c`, `homebrew.c`, `config.c`, `profile.c` |

`tools/run_guest.c` runs a guest program on the host. `tests/` has the host tests,
and `tests/guest/` the guest programs some checks use.

Not implemented: booting from a disc, encrypted disc partitions, USB storage, ES
tickets and title lists, and GameCube AX lists.

## Build and test

```sh
cmake -S cpu -B cpu/build
cmake --build cpu/build
ctest --test-dir cpu/build --output-on-failure
```

It needs CMake and a C99 compiler (GCC or Clang), and builds `gxToGx2/` with it.

## Run a guest

```sh
cpu/build/run_guest cpu/tests/guest/start.dol 100 0x80001000
```

The guest fixture writes 42 to `0x80001000` and halts with `sc`. Build it with
the pinned devkitPro container:

```sh
cpu/tests/guest/build.sh
```

[AGENTS.md](../AGENTS.md#debugging-guest-code) lists the environment variables that
`run_guest` takes.

## Memory map

| Guest range | Backing |
|---|---|
| 0x80000000 + 24 MiB | MEM1, cached |
| 0xC0000000 + 24 MiB | MEM1, uncached alias |
| 0x90000000 + 64 MiB | MEM2, cached |
| 0xD0000000 + 64 MiB | MEM2, uncached alias |
| 0xCC000000 + 64 KiB | Broadway MMIO hook, with the GX pipe at 0xCC008000 |
| 0xCD000000 + 32 KiB | Hollywood MMIO hook |
| 0xCD800000 + 32 KiB | The same Hollywood registers again, with the IPC registers first |
| 0xE0000000 + 16 KiB | Locked cache, when the guest enables it |

Low physical aliases for MEM1 (`0x00000000`) and MEM2 (`0x10000000`) are also
available for early boot code.

Guest memory is stored big-endian. Accessors convert to host order; on a
big-endian host (Wii U) the conversion compiles away.

## Interpreter notes

The interpreter is the reference for the recompiler and its fallback. It is one
`switch`, with helpers for CR/CA and effective addresses. Outside guest mode an
unsupported opcode halts with `WII_HALT_UNIMPLEMENTED` and leaves
`last_instruction` for diagnosis; in guest mode it raises a program exception.

An `sc` ends a run when r0 holds `WII_SC_EXIT_MARKER`, as the test programs do, or
when the guest has no system call handler. Any other `sc` goes to the guest.
