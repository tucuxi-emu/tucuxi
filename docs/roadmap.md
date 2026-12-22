# Roadmap

Tucuxi is organized into milestones. Each has a goal, an exit criterion that
can be checked (usually on a retail Wii U), and a set of GitHub issues in the
milestone of the same name. M1 to M3 are independent and can progress in
parallel; M4 builds on all three, and M5 on M4.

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
| 0.4.0 | Homebrew compatibility (M4, with what it needs from M1 and M3) | 15 of the 20 programs on the [homebrew list](homebrew.md) are usable on a Wii U |
| 0.5.0 | Graphics (M1): the GX features still missing | proposed: 15 of the 20 features on the [graphics list](graphics.md) are done, and Neverball, SuperTux Wii and ClassiCube show a correct picture on a Wii U |
| Up to 1.0.0 | Retail software (M5): discs and channels, over several releases | to be set |

### Work for 0.5.0

The [graphics list](graphics.md) has the features, their state and the order of
work. It comes before retail software because commercial games use nearly all
of these features, and because the missing ones are in the same code as the
largest [slow spots for 3D](performance.md#3d-shapes): each is fixed when the
feature beside it is written.

### Work for 0.4.0

1. **Survey.** Run every program on the list on the host VM and record where
   it stops. Fix what blocks the most programs first; the result may change
   the order below. [First results](homebrew.md#host-survey-2026-12-21):
   the length of GX command `0x48` comes first, then the programs that stop.
2. **Graphics.** Culling, which is written but off until the `gx_cull`
   fixture has run on a Wii U; then logic operations and EFB copies used as
   textures.
3. **Sound.** Nintendo's AX and homebrew's ASND and AESND are emulated
   ([ADR 0015](decisions/0015-homebrew-dsp-mixers.md)), which covers the
   listed programs seen to load a DSP program. The Wii U plays the
   result; it still has to be heard with each program.
4. **Input.** The pointer and acceleration (done for the GamePad), the Nunchuk
   (emulated, not yet tried on a Wii U), then the gyroscope as a Wii MotionPlus
   and the Classic Controller.
5. **LibreShop.** Version 0.3's network configuration, and downloads that end
   with a reset.

Two rules keep the releases apart without blocking either:

- **Speed work in 0.4.0** is limited to faults that stop a listed program
  from being usable, such as the slow 64-bit timer arithmetic that holds up
  Flapwii Bird. Other speed work goes with changes to the same code
  ([known slow spots](performance.md)).
- **Retail software** is checked once per release, by booting a WiiWare title
  on the host VM. That shows early if a change, speed work
  especially, would not suit it.

## Milestones

| Milestone | Goal | State |
|---|---|---|
| [M0 Foundations](#m0-foundations) | Unmodified libogc homebrew runs and draws on a Wii U | done |
| [M1 Textured graphics](#m1-textured-graphics) | Textures, TEV and raster state reach the screen | started; the focus of 0.5.0 |
| [M2 Speed](#m2-speed) | A same-ISA recompiler; the CPU benchmark at 60 fps | started |
| [M3 Wii Remote input](#m3-wii-remote-input) | Guest WPAD reads a Wii Remote through the emulated Bluetooth stack | started |
| [M4 Homebrew compatibility](#m4-homebrew-compatibility) | Real open-source homebrew runs: threads, storage, audio | started; was the focus of 0.4.0 |
| [M5 Disc boot](#m5-disc-boot) | A disc image you own boots to its title screen | planned |
| [M6 First release](#m6-first-release) | Something people can install and use | started |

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
state shadow exist, and textured TEV drawing works on a Wii U. Culling is
written but off until checked on a console, and full-size colour copies of the
EFB work as textures. What is missing is on the [graphics list](graphics.md).

**Exit criterion:** `gx_libogc_textured` (indexed geometry, an RGB5A3 and a
palette texture, `GX_MODULATE`, blending, depth test) renders on a Wii U and
matches the same program in Dolphin.

Main work: carry texture coordinates and per-draw state in frames; upload
textures and samplers to GX2; prototype TEV shaders as proposed in
[ADR 0004](decisions/0004-tev-on-latte.md) and measure them on hardware;
raster state; palette (TLUT) loads; EFB copies.

## M2 Speed

**Goal:** guest code runs near native speed on the Wii U. The block
recompiler runs `gx_cpu_bench` at 22.4 MIPS and 42 fps, against 3.98 MIPS for
the interpreter, while games need a large share of a 729 MHz Broadway. Because
Espresso runs Broadway's instruction set, a recompiler can copy most
instructions through and rewrite only memory accesses, branches, special
registers and system instructions.

**Exit criterion:** `gx_cpu_bench` runs at 60 fps on a Wii U (at least
32 MIPS) with the same checksum as the interpreter, and the interpreter
remains the reference that every recompiled block is tested against.

Main work: profile and speed up the interpreter (it stays as the fallback and
the reference); find out how an Aroma application can generate and run code;
write the recompiler ADR; build a block recompiler for integer code, then
floating point and paired singles.

## M3 Wii Remote input

**Goal:** a guest program's own WPAD code (libogc's, and later a game's)
reads a Wii Remote. Buttons work on a Wii U, from the GamePad or a
real Wii Remote. The pointer and acceleration work too, from the GamePad's
touchscreen and tilt. A Nunchuk is emulated but not yet tried on a Wii U; the
gyroscope and the Classic Controller are not emulated.

**Exit criterion:** a libogc program reads buttons, the accelerometer and IR
from a Wii Remote or the GamePad through `WPAD_ReadPending` on a Wii U.

Main work: a virtual remote that connects to the emulated controller, L2CAP
control and interrupt channels, and HID reports fed from the Wii U's input.

## M4 Homebrew compatibility

**Goal:** real open-source Wii homebrew, not only test programs, runs and is
playable.

**Exit criterion:** 15 of the 20 programs on the
[homebrew list](homebrew.md) (games, demos and an emulator) are usable on a
Wii U.

Main work: see [Work for 0.4.0](#work-for-040), and guest threads and the
scheduler, video interface timing and the remaining FPU behaviour. SD card
access and networking are done.

## M5 Disc boot

**Goal:** a Wii disc image the user dumped from their own disc boots.

**Exit criterion:** a retail game boots from an ISO or WBFS image to its title
screen. (The image is never part of the project or its tests.)

Main work: `/dev/di` over disc images, the apploader, ES titles, tickets and
contents, REL module loading.

## M6 First release

**Goal:** a tagged release that people can install and use without building
anything.

Main work: settings. The launcher, release packages and changelog exist, and
the [homebrew list](homebrew.md) is the start of a compatibility list.

## How milestones and issues work

- Every issue that belongs to a milestone is in the GitHub milestone of the
  same name. Issues without a milestone are triaged later.
- Labels say the area (`area: cpu`, `area: gx`, ...), the kind of work, and
  whether it needs a Wii U (`needs hardware`) or a maintainer decision
  (`design decision`).
- A milestone is done when its exit criterion has been shown on hardware and
  recorded in [`todos.md`](todos.md).
- The milestone, label and starter-issue definitions live in
  [`tools/github/project.json`](../tools/github/project.json) and are applied
  with `tools/github/bootstrap.py`.
