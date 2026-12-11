# WiiToWiiU

WiiToWiiU is an experimental compatibility layer for running Wii software in
Wii U mode, without switching to vWii. The long-term goal is native-adjacent
performance with GX graphics translated to GX2.

## Status

This is an early bring-up project, **not a game launcher yet**.

Implemented foundations include:

- a portable host-side PowerPC interpreter and guest memory model;
- DOL/ELF loaders and low-memory boot information;
- a virtual supervisor with SPR/BAT storage, guest exceptions and interrupt
  delivery;
- a minimal asynchronous IOS IPC mailbox with a few ES operations;
- Wii U hardware probes and a `vm_test` application, with recorded hardware
  results in the phase documentation;
- host tests and pinned devkitPro container builds.

Major pieces still missing include complete floating-point and paired-single
support, most IOS services and devices, a dynamic binary translator, the GX to
GX2 layer, and a retail-game boot path. The `vIOS` submodule is not required
for the host tests.

The `gxToGx2` submodule holds the start of the GX to GX2 layer: a host-tested
decoder for GX command streams. Capture, rendering and the rest of the
translation are not started.

## Why?

The Wii U supports Wii software through vWii, but its video output can be worse
than a Wii with high-quality cables. Wii U mode offers a possible path to better
video, but GX and GX2 are different enough that a translation layer is required.

The project also has to reproduce the environment around the CPU: Wii software
expects supervisor privileges, fixed memory addresses, direct hardware access
and Wii IOS services. None of those are directly available to an ordinary Wii U
application.

## Approach

1. **Correctness first:** use a portable interpreter as the bring-up engine and
   correctness reference.
2. **Recreate the guest environment:** translate guest memory accesses, model
   supervisor state and hardware registers, and implement IOS services behind
   the existing IPC interface.
3. **Translate graphics:** capture GX command streams and emit equivalent GX2
   work on a separate renderer thread.
4. **Optimize after correctness:** move from interpretation to PPC-to-PPC
   dynamic binary translation. Static rewriting remains an experiment, not the
   foundation, because retail binaries and self-modifying code make reliable
   static relocation difficult.

Whether the finished system can reach full speed is still unknown. The hardware
headroom is limited, so performance is a design constraint rather than a
guarantee.

## Design and progress

- `docs/cpu-side.md` — memory translation, virtual supervisor, IOS emulation
  and the execution-engine roadmap.
- `docs/phase1.md` — host VM and interpreter scope.
- `docs/phase2.md` — virtual supervisor and Wii U VM host.
- `docs/phase3.md` — IOS IPC and the boot path.
- `docs/phase4-gx2.md` — GX capture, TEV/vertex translation and GX2 renderer
  plan.
- `docs/README.md` — documentation index.
- `docs/code-standards.md` — style, Doxygen, tests, commits and bookkeeping.
- `docs/progress.md` — implementation progress generated from
  `docs/progress.json` by `tools/progress.py`.
- `docs/todos.md` — current status, prioritized TODOs and exit criteria.
- `docs/ci.md` — Forgejo Actions build and check jobs.

## Host build and checks

```sh
tools/check.sh
```

This builds the host VM and the `gxToGx2` decoder library, runs the C and
Python tests, validates the progress manifest, and runs Doxygen when installed. No devkitPro installation is needed
for these host-side checks.

## Building the test programs

Test programs live under `tools/wiiprogs` (Wii) and `tools/wiiuprogs` (Wii U).
Each builds inside the official devkitPro container, pinned by digest.

Wii Remote smoke test:

```sh
cd tools/wiiprogs/wiimote
./build.sh
```

This produces `wiimote.dol`; see `tools/wiiprogs/wiimote/README.md` for details.

Wii U GX2 smoke test:

```sh
cd tools/wiiuprogs/gx2_triangle
./build.sh
```

This produces `build/gx2_triangle.rpx` and `build/gx2_triangle.wuhb`; see
`tools/wiiuprogs/gx2_triangle/README.md` for details.

The first GX replay target:

```sh
cd tools/wiiuprogs/gx2_replay
./build.sh
```

The raw GX capture fixture is under `tools/wiiprogs/gx_raw_triangle`.

## AI disclosure

This project uses AI assistance for design review, implementation,
documentation and repetitive compatibility-layer code. Commits should disclose
when AI was used and why. Dolphin already provides excellent emulated graphics,
and the Wii U's limited, non-portable graphics pipeline makes the practical
return on this project uncertain; AI assistance makes the large amount of
tedious exploration and boilerplate more tractable. It does not replace code
review, testing or verification on real hardware.
