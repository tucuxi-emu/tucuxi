<img src="docs/images/tucuxi-icon.png" alt="The Tucuxi icon: a river dolphin leaping from the water" width="128" align="right">

# Tucuxi

**Run Wii software in Wii U mode, without switching to vWii.**

Website: <https://www.tucuxi-emu.app>

Tucuxi (*too-KOO-shee*) is an experimental compatibility layer for the Wii U.
It runs Wii programs inside an ordinary Wii U application: a Broadway
(PowerPC) virtual machine, emulated IOS services, and a translation layer that
turns the Wii's GX graphics commands into the Wii U's GX2. The name is a small
river dolphin, a nod to [Dolphin](https://dolphin-emu.org/), the Wii emulator
for PCs; this project tries to do something similar on the console itself.

> **Status: 0.4.0 preview. Tucuxi cannot run commercial games yet.** On a
> retail Wii U it runs Wii homebrew from a menu, with sound, an SD card, a
> network connection and the GamePad or a real Wii Remote, and LibreShop can
> download more. 16 of the 20 programs on the
> [homebrew list](docs/homebrew.md) are usable; most still run slower than on
> a Wii. A WiiWare title boots on the host VM, but not yet on the Wii U. If you
> want to play Wii games today, use vWii or Dolphin.

![The libogc threading demo's console on a Wii U GamePad through Tucuxi](docs/images/wiiu-console-threading-gamepad.jpg)

*The devkitPro threading example, an unmodified libogc console program,
running inside Tucuxi on a retail Wii U: its text is the Wii program's own
framebuffer, scanned out through the emulated video interface and shown on
the GamePad at 1x ([TV capture](docs/images/wiiu-console-threading-tv.jpg)).*

![A Wii program running on a Wii U GamePad through Tucuxi](docs/images/wiiu-gx-cpu-bench.gif)

*`gx_cpu_bench`, a Wii program, with its GX graphics drawn through GX2. This
capture is from the interpreter (7.5 fps); with the block recompiler the
same benchmark runs at 42 fps.*

Tucuxi is not affiliated with or endorsed by Nintendo. It contains no
Nintendo code, firmware, keys or games, and you need none to build or test it.

## What works today

The portable parts of what follows are covered by host tests, and the items marked
**hardware** have run on a retail Wii U (Aroma).

| Area | State |
|---|---|
| CPU | Broadway interpreter: integer, floating point, paired singles (including quantized loads/stores), the supervisor model (SPRs, BATs, exceptions, decrementer), the instruction cache and the locked cache. Unmodified libogc programs run to completion. A same-ISA block recompiler with block chaining runs guest code natively on the Wii U, falling back to the interpreter per instruction (**hardware**). |
| Memory | Guest MEM1/MEM2 mapped into the Wii U address space with `OSMapMemory` (**hardware**). |
| IOS | IPC mailbox with asynchronous replies and interrupts; ES serving an installed title's contents (`tools/wad.py` installs a WAD with the user's own key); STM power and reset events; `/dev/fs` with a NAND backed by a host or SD-card directory and a generated SYSCONF. A WiiWare title boots on the host VM. |
| SD card and network | A FAT32 SD card backed by a folder, and TCP/UDP sockets with host name lookups (**hardware**: LibreShop downloads and installs an app). No USB storage. |
| Input | An emulated Bluetooth controller and a paired virtual Wii Remote that libogc's and the Nintendo SDK's Bluetooth stacks accept. On the Wii U the GamePad's buttons, or a real Wii Remote, drive it (**hardware**: `wpad_test`). The GamePad's touchscreen is the pointer, and its tilt is passed on. A Nunchuk is emulated (**hardware**: WiiDoom), and a settings file maps the GamePad's buttons and sticks. One player only; no gyroscope or Classic Controller. |
| Audio | DSP emulation of the mailbox protocol, the SDK's AX command lists and libogc's ASND and AESND mixers, played on the TV and GamePad, and stretched when the guest is too slow (**hardware**: OpenHCL). |
| Video | Video interface with retrace interrupts timed from the guest's own timing registers; the external framebuffer is converted to RGB with integer maths and shown at whole-number scales on the TV and GamePad (**hardware**: libogc console programs show their text). |
| Graphics | GX command capture and decode, XF transform, indexed vertex arrays, texture decoding (every GX format, cached across frames), TEV shaders generated per state and compiled on the console, an offscreen EFB, and EFB copies as textures at full size (**hardware**: a libogc spinning triangle runs at 60 fps, and textured 2D and 3D homebrew draws correctly). Culling, lighting, scissor and logic operations are among the 20 features still missing or switched off ([graphics list](docs/graphics.md)), which are the focus of 0.5.0. |
| Speed | `gx_cpu_bench` on the Wii U: 22.4 MIPS and 42 fps with the recompiler before the speed work in 0.4.0, against 3.98 MIPS with the interpreter (**hardware**). An idle guest skips to its next retrace and sleeps, so a light guest uses little CPU (**hardware**: 8.4%). Homebrew runs at 23% to 98% of a Wii's speed in most of the programs tried, OpenHCL at 93% (**hardware**). Real games need several times more (see the [roadmap](docs/roadmap.md)). |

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

On Linux or macOS with CMake, a C99 compiler (GCC or Clang) and Python 3:

```sh
tools/check.sh
```

This builds the host VM, the GX library and the launcher's menu, and runs
every C and Python test.
No devkitPro installation is needed.

Run a Wii program on the host VM:

```sh
cpu/build/run_guest <program.dol> [max-instructions] [dump-address]
```

The Wii and Wii U test programs under `tools/wiiprogs/` and
`tools/wiiuprogs/` build in the project's
[build image](tools/container/README.md) (devkitPro's plus a shader compiler), pinned
by digest; you need Podman, Docker or Apple's `container`:

```sh
tools/wiiprogs/gx_libogc_spin/build.sh     # a Wii program (.dol)
tools/wiiuprogs/vm_test/build.sh           # the Wii U harness (.wuhb)
```

Shared Wii U host code used by these programs, such as the guest RAM
mapping, lives in [`lib/`](lib/README.md).

### Running homebrew on a Wii U

A release is one package to extract onto the Wii U's SD card
(`tucuxi-<version>.zip`, `.7z` or `.tar.gz`; see
[docs/releases](docs/releases/README.md)). It holds the **Tucuxi** menu,
the **Tucuxi VM** app that runs programs, two sample programs and
[LibreShop](https://github.com/OpenShopChannel/libreshop-client) for
downloading more homebrew. With [Aroma](https://aroma.foryour.cafe/)
installed, open **Tucuxi**, pick an app from the Wii's SD card
(`sd:/wiiu/vm/sd/apps`) and press A (in builds newer than 0.4.0, A shows its
details first and A again starts it). The GamePad's buttons act as the
program's Wii Remote (D-pad, A, B, X as 1, Y as 2, + and −, TV as HOME);
a real Wii Remote on channel 0 takes over. Programs return to the menu when
they exit; HOME opens the Wii U HOME Menu. [Installing and using
Tucuxi](docs/install.md) has the details.

Try it on the host first with `cpu/build/run_guest program.dol 150000000`;
`WII_XFB_DUMP=screen.ppm` writes what the program shows at the end.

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
