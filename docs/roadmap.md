# Roadmap

Tucuxi is organized into milestones. Each has a goal, an exit criterion that
can be checked (usually on a retail Wii U), and a set of GitHub issues in the
milestone of the same name. M4 builds on M1 to M3, and M5 on M4.

The detailed working checklist is [`todos.md`](todos.md), and per-area
progress is in [`progress.md`](progress.md). This page is the overview.

## Release plan

This plan is tentative. The order is homebrew first, then retail software:
homebrew uses the same graphics, input, sound and IOS code that retail software
needs, and is easier to debug.

Speed (M2) is not a release of its own. The [known slow spots](performance.md)
are fixed when other work reaches that part of the code, so that nothing is
written twice.

| Release | Focus | Ready when |
|---|---|---|
| 0.4.0 | Homebrew compatibility (M4, with what it needs from M1 and M3) | Released 2026-12-22: 16 of the 20 programs on the [homebrew list](homebrew.md) are usable on a Wii U; 15 were needed |
| 0.4.1 | The graphical menu and fixes for Aroma's plugins, ahead of 0.5.0 | Released 2026-12-26 |
| 0.5.0 | Graphics (M1): the GX features still missing | Released 2026-12-28: 16 of the 20 features on the [graphics list](graphics.md) are done; 15 were needed. Neverball, SuperTux Wii and ClassiCube show a correct picture on a Wii U |
| 0.6.0 | The first retail software (M5): WiiWare channels and disc images from the menu | Released 2026-12-30: a disc game and two WiiWare titles are played on a Wii U, at a third to three quarters of full speed |
| Up to 1.0.0 | More retail software (M5) at a playable speed, over several releases | to be set |

### Work for 0.5.0

The [graphics list](graphics.md) has the features, their state and the order of
work. It comes before retail software because commercial games use nearly all
of these features, and because the missing ones are in the same code as the
largest [slow spots for 3D](performance.md#3d-shapes): each is fixed when the
feature beside it is written.

### Left over from 0.4.0

- **Programs.** FCE Ultra GX stops by itself on the host
  VM, for unknown reasons. Neverball runs there and on a Wii U, where it is slow. ClassiCube shows a correct picture and is too slow to play.
- **Input.** The gyroscope as a Wii MotionPlus, and the Classic Controller.
- **LibreShop.** Version 0.3's network configuration, and downloads that end
  with a reset.

Two rules keep the releases apart without blocking either:

- **Speed work** is limited to faults that stop a listed program from being
  usable. Other speed work goes with changes to the same code
  ([known slow spots](performance.md)).
- **Retail software** is checked once per release, by booting a WiiWare title
  on the host VM. That shows early if a change, speed work
  especially, would not suit it.

## Milestones

| Milestone | Goal | State |
|---|---|---|
| [M0 Foundations](#m0-foundations) | Unmodified libogc homebrew runs and draws on a Wii U | done |
| [M1 Textured graphics](#m1-textured-graphics) | Textures, TEV and raster state reach the screen | started; 16 of 20 features done in 0.5.0 |
| [M2 Speed](#m2-speed) | A same-ISA recompiler; the CPU benchmark at 60 fps | started |
| [M3 Wii Remote input](#m3-wii-remote-input) | Guest WPAD reads a Wii Remote through the emulated Bluetooth stack | done |
| [M4 Homebrew compatibility](#m4-homebrew-compatibility) | Real open-source homebrew runs: threads, storage, audio | exit criterion met in 0.4.0; three issues and some faults open |
| [M5 Disc boot](#m5-disc-boot) | A disc image you own boots to its title screen | exit criterion met in 0.6.0; speed and other titles open |
| [M6 First release](#m6-first-release) | Something people can install and use | done |

## M0 Foundations

Done. The host VM runs unmodified libogc programs; `vm_test` runs them on a
retail Wii U with guest memory mapped through `OSMapMemory`; GX output is
captured, decoded and drawn with GX2 (a 3,600-frame spinning triangle at
60 fps, matching the host run exactly); IOS has an IPC mailbox, ES basics, an
emulated Bluetooth controller and a NAND filesystem; `gx_cpu_bench` measured
the interpreter at 3.98 MIPS on hardware.

## M1 Textured graphics

**Goal:** the GX state that almost every real program uses is drawn, not only
decoded. Texture decoding (all formats), indexed vertices and the TEV/BP
state shadow exist, and textured TEV drawing works on a Wii U. Culling
works, and full-size colour copies of the
EFB work as textures. What is missing is on the [graphics list](graphics.md).

**Exit criterion:** `gx_libogc_textured` (indexed geometry, an RGB5A3 and a
palette texture, `GX_MODULATE`, blending, depth test) renders on a Wii U and
matches the same program in Dolphin. It renders on a Wii U with the expected
colours (2026-12-14); the comparison with Dolphin has not been recorded.

Done: texture coordinates and per-draw state in frames, texture and sampler
upload, TEV shaders ([ADR 0004](decisions/0004-tev-on-latte.md)), palettes,
depth, blending, culling, the alpha test, line and point sizes, scissor and
mipmaps. Remaining work, in order: the
other EFB copies and the pixel features (fog, logic operations, indirect and Z textures).

## M2 Speed

**Goal:** guest code runs near native speed on the Wii U. The block
recompiler runs `gx_cpu_bench` at 22.4 MIPS and 42 fps, against 3.98 MIPS for
the interpreter, while games need a large share of a 729 MHz Broadway. Because
Espresso runs Broadway's instruction set, a recompiler can copy most
instructions through and rewrite only memory accesses, branches, special
registers and system instructions.

**Exit criterion:** `gx_cpu_bench` runs at 60 fps on a Wii U (at least
32 MIPS) with the same checksum as the interpreter, and the interpreter
remains the reference that every recompiled block is tested against. The last
measurements, 41.6 fps for 0.2.0 and 21.86 MIPS for 0.2.1, are from before the
speed work in 0.4.0.

Done: the hardware probe, the recompiler for integer, floating-point and
paired-single code ([ADR 0009](decisions/0009-same-isa-block-recompiler.md)),
and block chaining. Remaining work: measure `gx_cpu_bench` again on a Wii U,
then the recompiler's [known slow spots](performance.md#recompiler).

## M3 Wii Remote input

Done. A guest program's own WPAD code (libogc's, and later a game's) reads a
Wii Remote through the emulated Bluetooth controller
([ADR 0003](decisions/0003-wpad-bluetooth-emulation.md)).

**Exit criterion:** a libogc program reads buttons, the accelerometer and IR
from a Wii Remote or the GamePad through `WPAD_ReadPending` on a Wii U. Met with
`wpad_test` (libogc's `WPAD_ScanPads` calls it) and the GamePad, whose
touchscreen is the pointer and whose tilt is passed on.

A real Wii Remote with a Nunchuk plays WiiDoom on a Wii U. Its acceleration and
infrared dots are passed on too, but have not been checked there. The gyroscope
(Wii MotionPlus) and the Classic Controller are not emulated.

## M4 Homebrew compatibility

**Goal:** real open-source Wii homebrew, not only test programs, runs and is
playable.

**Exit criterion:** 15 of the 20 programs on the
[homebrew list](homebrew.md) (games, demos and an emulator) are usable on a
Wii U. Met by 0.4.0, with 16.

Done: SD card access, networking and sound. Remaining work: what is
[left over from 0.4.0](#left-over-from-040), test programs for guest threads,
a hardware run of the NAND test, and the remaining FPU behaviour.

## M5 Disc boot

**Goal:** a Wii disc image the user dumped from their own disc boots.

**Exit criterion:** a retail game boots from an ISO or WBFS image to its title
screen. (The image is never part of the project or its tests.)

Met by 0.6.0. Done so far: ISO and WBFS images with their encrypted partitions, the disc's
loader ([the process](disc-images.md)), an installed title's contents through
ES, and self-contained REL modules. The Wii U's menu
lists images, and a game started from it on a Wii U is played past its title screen,
at 50 to 79% of full speed (2026-12-30). Remaining work: speed, ES tickets and title lists,
other programs on a disc, and REL modules that import from others.

## M6 First release

Done. A tagged release can be installed and used without building anything:
since 0.3.0 it is one SD card package with a menu
([installing](install.md)), and 0.4.0 added a
[settings file](configuration.md) and a [compatibility list](homebrew.md).

## How milestones and issues work

- Every issue that belongs to a milestone is in the GitHub milestone of the
  same name. Issues without a milestone are triaged later.
- Labels say the area (`area: cpu`, `area: gx`, ...), the kind of work, and
  whether it needs a Wii U (`needs hardware`) or a maintainer decision
  (`design decision`).
- A milestone is done when its exit criterion has been shown on hardware and
  recorded in [`todos.md`](todos.md). Its GitHub milestone is closed when no
  issue in it is open either.
- The label and milestone definitions and the first issues live in
  [`tools/github/project.json`](../tools/github/project.json) and are applied
  with `tools/github/bootstrap.py`. Later issues exist only on GitHub.
