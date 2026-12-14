# Tucuxi

**Run Wii software in Wii U mode, without switching to vWii.**

Tucuxi (*too-KOO-shee*) is an experimental compatibility layer for the Wii U.
It runs Wii programs inside an ordinary Wii U application: a Broadway
(PowerPC) virtual machine, emulated IOS services, and a translation layer that
turns the Wii's GX graphics commands into the Wii U's GX2. The name is a small
river dolphin, a nod to [Dolphin](https://dolphin-emu.org/), the Wii emulator
for PCs; this project tries to do something similar on the console itself.

> **Status: early bring-up. Tucuxi cannot run games yet.** It runs small
> libogc homebrew test programs on a retail Wii U. If you want to play Wii
> games today, use vWii or Dolphin.

![A Wii program running on a Wii U GamePad through Tucuxi](docs/images/wiiu-gx-cpu-bench.gif)

*`gx_cpu_bench`, a Wii program, running inside Tucuxi on a retail Wii U
GamePad: its GX graphics are drawn through GX2. The overlay shows the
current state of things: 7.5 fps, with the interpreter keeping one CPU core
at 99%. Speeding up the CPU emulation with a recompiler (milestone M2)
is next.*

Tucuxi is not affiliated with or endorsed by Nintendo. It contains no
Nintendo code, firmware, keys or games, and you need none to build or test it.

## What works today

Everything below is covered by host tests, and the items marked
**hardware** have run on a retail Wii U (Aroma).

| Area | State |
|---|---|
| CPU | Broadway interpreter: integer, floating point, paired singles (including quantized loads/stores), the supervisor model (SPRs, BATs, exceptions, decrementer). Unmodified libogc programs run to completion. |
| Memory | Guest MEM1/MEM2 mapped into the Wii U address space with `OSMapMemory` (**hardware**). |
| IOS | IPC mailbox with asynchronous replies and interrupts; ES title ID; an emulated Bluetooth controller that libogc's Bluetooth stack initializes against; `/dev/fs` with a NAND backed by a host or SD-card directory and a generated SYSCONF. |
| Graphics | GX command capture and decode, XF transform, indexed vertex arrays, texture decoding (every GX format), TEV/BP state shadowing, and a GX2 renderer for coloured geometry (**hardware**: a libogc spinning triangle runs at 60 fps). Textures and TEV do not reach the screen yet. |
| Speed | 3.98 MIPS on the Wii U with the interpreter (`gx_cpu_bench`, **hardware**). Real games need roughly a hundred times that, so a recompiler is the main performance task (see the [roadmap](docs/roadmap.md)). |

## Why

The Wii U runs Wii software through vWii, a separate Wii mode that renders at
the Wii's resolution and scales the picture, which can look worse than a real
Wii on good cables. Running Wii software in Wii U mode could offer better
output, GamePad integration and Wii U features. It is
hard: GX and GX2 are very different GPUs, and Wii software expects
supervisor privileges, fixed addresses, direct hardware access and the Wii's
IOS, none of which a Wii U application has.

The Wii U CPU (Espresso) is a direct descendant of the Wii's Broadway and
runs the same instruction set, paired singles included. That is the reason
this project can be fast at all: a recompiler can copy most guest
instructions through unchanged instead of translating them to another
architecture.

## Approach

1. **Correctness first.** A portable interpreter is the bring-up engine and
   the reference that every later engine is tested against.
2. **Recreate the environment.** Map guest memory, model supervisor state and
   hardware registers, and implement IOS services behind the real IPC
   interface, so unmodified software runs.
3. **Translate graphics.** Capture GX command streams and draw them with GX2.
4. **Then go fast.** Replace the interpreter's hot paths with a same-ISA
   block recompiler on the Wii U.

The design is written down in [`docs/`](docs/README.md), with the decisions
behind it in [`docs/decisions/`](docs/decisions/README.md).

## Building and testing

On Linux or macOS with CMake, a C11 compiler and Python 3:

```sh
tools/check.sh
```

This builds the host VM and the GX library and runs every C and Python test.
No devkitPro installation is needed.

Run a Wii program on the host VM:

```sh
cpu/build/run_guest <program.dol> [max-instructions] [dump-address]
```

The Wii and Wii U test programs under `tools/wiiprogs/` and
`tools/wiiuprogs/` build in the official devkitPro container, pinned by
digest; you need Podman, Docker or Apple's `container`:

```sh
tools/wiiprogs/gx_libogc_spin/build.sh     # a Wii program (.dol)
tools/wiiuprogs/vm_test/build.sh           # the Wii U harness (.wuhb)
```

Shared Wii U host code used by these programs, such as the guest RAM
mapping, lives in [`lib/`](lib/README.md).

[Testing on hardware](docs/hardware-testing.md) explains how to run `vm_test`
on a Wii U and what to send back. Hardware reports are one of the most useful
contributions.

## Contributing

Contributions are welcome. Start with [CONTRIBUTING.md](CONTRIBUTING.md), the
[roadmap](docs/roadmap.md) and the issues labelled
[`good first issue`](https://github.com/tucuxi-emu/tucuxi/issues?q=is%3Aopen+label%3A%22good+first+issue%22).
Everyone taking part follows the [code of conduct](CODE_OF_CONDUCT.md).

## How this project is built (AI disclosure)

Tucuxi is human-designed and AI-implemented, and it is checked on real
hardware.

- **Design is the maintainer's.** The original plan and the major engineering
  decisions (the CPU and memory model, the IOS request scheduling built on a
  binary heap, how graphics are translated) were made by the maintainer and
  are recorded in the [ADRs](docs/decisions/README.md).
- **Most of the code is written by AI coding agents** working under that
  direction: local open-weight models where they are good enough, and cloud
  models such as Anthropic's Claude where they are not. The pinned FAQ issue
  lists them. Designs are argued between models and the
  maintainer before code is written, and commits say what was AI-assisted.
- **Every change is reviewed and tested.** Nothing reaches `main` without a
  pull request, host tests cover each instruction, device and service, and the
  important results are verified on a retail Wii U. The host VM and the
  console are expected to agree exactly, down to the benchmark checksum.

Why AI at all? Emulating the Wii inside the Wii U means writing out a very
large number of instruction encodings, register layouts, memory offsets and
protocol details. None of it is out of reach by hand, but it is slow and
tedious: the maintainer estimates that what took about three days with AI
agents would have taken around four weeks of full-time work. For a project
with this much mechanical detail, that trade-off is worth it, as long as
everything is still designed, reviewed and verified by a person. AI does not
replace any of those steps, or the many trips with an SD card between the PC
and the Wii U.

Contributions written with AI help are welcome under the same rules (see
[CONTRIBUTING.md](CONTRIBUTING.md#ai-assisted-contributions)).

## License

Tucuxi is free software, released under the
[GNU General Public License, version 2 or (at your option) any later
version](LICENSE). This keeps it compatible with Dolphin's license, so code
can move between the projects in both directions.

Wii, Wii U and related names are trademarks of Nintendo. They are used here
only to describe the hardware and software this project works with.
