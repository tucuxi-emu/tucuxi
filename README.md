<img src="docs/images/tucuxi-icon.png" alt="The Tucuxi icon: a river dolphin leaping from the water" width="128" align="right">

# Tucuxi

**Run Wii software in Wii U mode, without switching to vWii.**

Website: <https://www.tucuxi-emu.app> · Videos: [Tucuxi on YouTube](https://www.youtube.com/@tucuxi-emu)

Tucuxi (*too-KOO-shee*) is an experimental compatibility layer for the Wii U.
It runs Wii programs inside an ordinary Wii U application: a Broadway
(PowerPC) virtual machine, emulated IOS services, and a translation layer that
turns the Wii's GX graphics commands into the Wii U's GX2. The name is a small
river dolphin, a nod to [Dolphin](https://dolphin-emu.org/), the Wii emulator
for PCs; this project tries to do something similar on the console itself.

> **Status: 0.6.0 preview. Tucuxi runs Wii homebrew, and the first few commercial
> games**, which are still slow. Most programs run slower than on a Wii. If you want to play
> Wii games today, use vWii or Dolphin.

[![Watch the video on YouTube: Wii apps in Wii U mode, with SuperTux Wii being played](https://i.ytimg.com/vi/q0YcCwceX94/maxresdefault.jpg)](https://www.youtube.com/watch?v=q0YcCwceX94)

*Select the picture to watch the video on YouTube. It was recorded on a real Wii U.*

![The Tucuxi menu on a TV: a list of Wii homebrew with icons, versions and labels such as Runs, 71%](docs/images/wiiu-menu.jpg)

| | |
|---|---|
| ![OpenHCL's title screen](docs/images/wiiu-openhcl-title.jpg) | ![OpenHCL being played: a stone castle with ladders, spikes and a blue flame](docs/images/wiiu-openhcl-game.jpg) |
| *[OpenHCL](https://github.com/JeffRuLz/OpenHCL), a Wii homebrew game, running in Tucuxi* | *It plays with sound, at 93% of a Wii's speed* |
| ![SuperTux Wii being played: Tux on a wooden platform above an icy landscape](docs/images/wiiu-supertux.jpg) | ![Neverball: a grey ball on a green field with coins](docs/images/wiiu-neverball.jpg) |
| *[SuperTux Wii](https://github.com/DeltaResero/SuperTux-Wii)* | *[Neverball](https://github.com/Neverball/neverball), a 3D game, still slow* |
| ![The details of ASCII Odyssey in the menu](docs/images/wiiu-menu-details.jpg) | ![The same details on the GamePad's screen](docs/images/wiiu-menu-details-gamepad.jpg) |
| *Details of an app, with how well it runs* | *The same on the GamePad, where touch works too* |

*Screenshots from a retail Wii U.*

Tucuxi is not affiliated with or endorsed by Nintendo. It contains no
Nintendo code, firmware, keys or games, and you need none to build or test it.

## What it can do

- **Run Wii homebrew from a menu** on the TV and the GamePad, and come back to
  the menu when a program exits.
- **Download more homebrew** with
  [LibreShop](https://github.com/OpenShopChannel/libreshop-client), which is
  included, and manage its files with a small file manager.
- **Use the GamePad as a Wii Remote** with a Nunchuk: buttons, tilt, and the
  touchscreen as the pointer. A real Wii Remote works as well. The buttons can
  be [changed](docs/configuration.md).
- **Start games from disc images and channels from WAD files** that you own. This is
  new: one disc game and three WiiWare titles have been run on a Wii U, none at
  full speed. The keys are read from your own console.
- **Play sound**, and give programs an SD card and a network connection.

What it cannot do yet: run most commercial games, USB storage, more than one player,
the Classic Controller, the Wii MotionPlus, and
[a few graphics features](docs/graphics.md).

### How well programs run

17 of the 20 programs on the [homebrew list](docs/homebrew.md) are usable on a
Wii U. Some examples, measured with 0.4.0 to 0.6.0:

| Program | Result | Speed |
|---|---|---|
| LibreShop | Downloads and installs apps | |
| OpenHCL | Plays very well, with sound | 94–97% |
| SuperTux Wii | Plays well, with sound | 96% |
| Tetwiis | Plays, with music | 55% |
| 240p Test Suite | Correct picture; some parts are slow | 71% |
| ASCII Odyssey | Plays, with music | 63% |
| WiiDoom | Plays with a Wii Remote and Nunchuk | 27% |
| Neverball, ClassiCube | Correct picture, but too slow to play | 2–16% |

More results are on the [compatibility site](https://compat.tucuxi-emu.app).
[What works, in detail](docs/what-works.md) goes through the emulated hardware
part by part.

## Try it on a Wii U

You need a Wii U with [Aroma](https://aroma.foryour.cafe/).

1. Download the package (`.zip`, `.7z` or `.tar.gz`, all the same) from the
   [releases](https://github.com/tucuxi-emu/tucuxi/releases).
2. Extract it onto the Wii U's SD card.
3. Open **Tucuxi** on the Wii U, choose a program and start it.
4. To add homebrew, use LibreShop, or copy an app's folder into
   `sd:/wiiu/vm/sd/apps`.

While a program runs, the GamePad's **TV** button is the Wii Remote's HOME,
which leaves most programs. The GamePad's own **HOME** opens the Wii U HOME
Menu. [Installing and using Tucuxi](docs/install.md) has the rest.

Reports of what works and what does not are one of the most useful
contributions: see [testing on hardware](docs/hardware-testing.md).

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

For homebrew, 150000000 instructions are a good start, and
`WII_XFB_DUMP=screen.ppm` writes what the program shows at the end.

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

[Testing on hardware](docs/hardware-testing.md) explains how to run your own
build on a Wii U and what to send back.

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
