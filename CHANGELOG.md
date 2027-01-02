# Changelog

All notable changes to Tucuxi are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/); versions follow
semantic versioning.

## [Unreleased]

### Added

- `disc_probe`, a Wii U program that finds out whether a Wii disc in the console's
  drive can be read in Wii U mode. It cannot: the system knows the disc but gives
  no data.
- `usb_probe`, a Wii U program that lists the partitions of a USB drive and measures
  how fast it can be read.
- The **Discs** tab also lists the images on a USB drive formatted as FAT32 or exFAT,
  in `usb:/wbfs` (as USB Loader GX keeps them) and `usb:/wiiu/vm/discs`. Tucuxi only
  reads the drive.
- `frame_dump`, a setting for debugging: ZL + ZR + - on the GamePad saves how the next
  picture is drawn to the SD card. That is the graphics commands with their times, the
  textures and shaders, and the TV's and the GamePad's picture after every draw.
  `tools/frame_dump.py` makes a page of it.

### Fixed

- The frame rate in the debug overlay, the reports and `tools/sessions.py` counts
  the pictures that were shown. It also counted frames that only make a texture:
  twice as many for one WiiWare title. The profile's windows say `pictures=`
  instead of `frames=`, and `tools/sessions.py` corrects older reports.

### Changed

- A disc's own settings go by the disc's ID (`titles/disc-<ID>.ini`), so that every
  copy of a game has the same ones. The menu renames the files of earlier versions,
  which then no longer find them.
- The **Discs** tab says whether an image is on the SD card or the USB drive.
- Reports have the time the Wii U's graphics chip takes to draw (`gpu_ms`).
- The pixel shaders calculate in floats instead of integers, which the Wii U's graphics
  chip does several at a time, with the same results. The shaders kept on the SD card
  are compiled again the first time each program runs.
- The sound mixer for software that uses Nintendo's sound library is 6 to 40 times
  faster on a PC, with the same output: it passes over the voices that are not
  playing and copies its blocks straight from memory. On a Wii U it took 16% of the
  time in one disc game and now takes 2%; a scene there went from 70% to 84% of full
  speed.

## [0.6.0] - 2026-12-30 (preview)

The first commercial software: channels installed from WADs and games on disc
images start from the menu. The Wii's NAND is one checked file, each title can have
its own settings, and there is a debug overlay. Release notes:
[docs/releases/0.6.0.md](docs/releases/0.6.0.md).

### Added

- `tools/sd_style.py` tells, without running a program, whether it can be
  misled about the type of the SD card.
- The menu lists the WiiWare titles installed in the Wii's NAND
  (filled by `tools/wad.py install` for now) and starts them. One
  plays on a Wii U, at about a third of full speed.
- The menu has a tab for the channels in the Wii's NAND and one for the homebrew
  on the SD card. Left and right change the tab, ZL and ZR move five rows, and
  it opens at what was started last.
- `vwii_probe`, a Wii U program that finds out whether channels can be installed
  without a PC: it reads the channels in the console's Wii mode and says whether
  the console's Wii keys can be read, without showing them.
- A format for the Wii's NAND in one file (`wii/nand_image.h`): every block has a
  checksum, a change is there completely or not at all, and a damaged newest state
  is given up for the one before.
- `nand_tool` lists and checks a NAND on a computer, and copies between a folder
  and a NAND file. `run_guest` takes a file for `WII_NAND_ROOT`, and starts a
  title in the NAND by its path there, `nand:/title/...`.
- Channels on the NAND tab have the picture they show in the Wii Menu: a still of
  the moment that shows the title, read from the channel itself.
- Channels can be installed from the menu, without a PC: on the NAND tab, Y (or -
  on a Wii Remote) lists the WADs in `sd:/wiiu/vm/wads` with their names and
  pictures. The key is read from the console while it is needed and never saved.
- `nand_tool install` puts a channel from a WAD into a NAND file: all of it, or
  nothing. An update keeps the saves.
- Each title can have its own settings: in the menu, choose Settings in its
  details. They are kept in `sd:/wiiu/vm/titles` and hold only what differs from
  `config.ini`.
- A debug overlay: frames per second, speed, draws, vertices and where the
  processor's time goes, over the picture. Each line, the corner and the screens
  are settings (`[overlay]`), for every title or for one.
- Disc images: ISO and WBFS files, in one file or several, with their encrypted
  partitions. `/dev/di` opens a partition and reads decrypted data, and
  `run_guest` starts the game on an image by running the disc's own loader.
- The menu has a **Discs** tab for the images in `sd:/wiiu/vm/discs`, and the VM
  starts them. The keys are the console's own, read when needed and wiped.
- ES answers for ticket views, the running title's TMD and time limits, which
  games on a disc ask for when they start.
- `WII_IPC_TRACE` in `run_guest` lists a program's requests to IOS.

### Changed

- The Wii's NAND is one file on the SD card, `sd:/wiiu/vm/nand.bin`, instead of
  the folder `sd:/wiiu/vm/nand`: a power cut or a full card leaves the state
  before, and file attributes are kept. The menu moves an existing folder into it
  and leaves the folder as it is.
- `/tmp` in the NAND is empty when a program starts, as on a Wii.
- A frame takes 2048 draws instead of 512, and the limit is a setting
  (`draw_limit` in `[graphics]`, up to 4096). WiiWare titles went over it and lost
  what they drew last. `vm_test.txt` and `tools/sessions.py` say how many draws a
  title's busiest frame wanted.
- Vertices whose positions, normals, colours or coordinates are in arrays or are
  integers, and coordinates made from normals, take a short path
  (`gx/vertex_batch.h`): 4 to 5 times as fast on a Mac. Every vertex of the two
  WiiWare titles measured takes it. Reports say how many vertices still need the
  long one (`general_vertices`).

### Fixed

- Old homebrew such as WiiXL finds its files on the SD card. Our card said that
  it was already set up, and libogc 1.7.0 then takes it for a small, old card
  and reads the wrong places.
- A program that replaces code in memory runs the new code with the recompiler,
  too. Blocks made from the old code were kept, and a loader that erases itself
  while it runs, as WiiWare's does, crashed.
- A program that sets its clock back after the VM has started to pace it no
  longer stops for good on a blue screen, as a WiiWare title did.
- The recompiler skips the time a program spends in the Nintendo SDK's waiting
  loop, as the interpreter did. A WiiWare title ran at 1% of full speed.
- Pictures have the palette they were drawn with when a program loads several
  into the same place in one frame. All had the last one, so a WiiWare title's
  pictures were green. They also stay decoded when another palette is loaded.
- The viewport's depth range is applied. A program that puts the depth back with
  a rectangle drawn at the far end lost what it drew next: a WiiWare title's
  message text was missing.
- `tools/wad.py` installs WADs that need the Korean key or Wii mode's, too.
- The Wii settings no longer allow EuRGB60, which only a PAL console has. A
  WiiWare title changed to it and the Wii's own video library stopped it before
  its first picture. A settings file already on the SD card is corrected.
- Locked-cache DMA and every other bulk copy move whole ranges instead of one
  checked byte at a time: 512 bytes took 2.4 us on a Mac and take 0.02 us. A
  WiiWare title spent 25% of its time there.
- Recompiled `psq_l` and `psq_st` of the types and addresses that are not
  inline (integers, the locked cache) take less than half the time.
- `dcbi`, `dcbt`, `dcbtst`, `sync`, `eieio` and `isync` cost nothing in
  recompiled code, and `dcbi` no longer ends a block.
- A program can record a display list while it runs (`GX_BeginDispList`,
  `GXBeginDisplayList`). The commands were drawn at once and the list stayed
  empty, with a size that made no sense; a game on a disc stopped there.
- The virtual Wii Remote answers that nothing is there when a program looks for
  a Wii MotionPlus. It answered with zeros, and a game hung up on it again and
  again.
- Reading a disc takes the guest's time that a drive needs. A game that starts
  several reads at once lost track of them when all were done immediately, and
  stayed black after its first screen.
- The Wii settings say that the Wii MotionPlus video was shown, as on a console
  in use. Without that a game starts another program for it, which does not work
  yet. A settings file already on the SD card gets the item.
- Some pictures were compared with guest memory in every frame, although nothing
  had written to them; how often depended on their place in the cache. A disc title
  spent 43% of its time on it.

## [0.5.0] - 2026-12-28 (preview)

Much more complete graphics: 16 of the 20 features on the
[graphics list](docs/graphics.md) work, SuperTux Wii is playable and Neverball
shows a correct picture. A file manager, permissions for the Wii's SD card, and
a faster start. Release notes:
[docs/releases/0.5.0.md](docs/releases/0.5.0.md).

### Added

- `tools/dev-build.sh` builds Tucuxi Dev and Tucuxi VM Dev, which are installed
  beside a release with reports and a shader store of their own.
- Culling: the sides of 3D shapes that a program hides are no longer drawn
  (feature 1 of the [graphics list](docs/graphics.md)).
- Colour and lighting: a shape can take its colour from a register, up to
  eight lights shine on it, and the second colour channel works (features 2, 3
  and 4 of the [graphics list](docs/graphics.md)). `gx_light` tests them.
- Tucuxi Dev keeps the reports of every run in a folder of its own, and
  `tools/sessions.py` collects and compares them
  ([how](docs/hardware-testing.md#sessions)).
- Scissor box: what a program cuts off is no longer drawn, and lines and points
  have the size it asks for (features 10 and 5 of the
  [graphics list](docs/graphics.md)). `gx_scissor` tests them.
- `vm_test.txt` counts shapes that were lost (`dropped_draws`).
- Mipmaps: a program's own smaller versions of a texture are used in the
  distance, with its LOD bias and anisotropic filtering (features 6 and 7 of the
  [graphics list](docs/graphics.md)). `gx_mipmap` tests them.
- Copies of the picture at half size, in greyscale, of a single channel and of the
  depth, which many effects are made with (features 16 to 18 of the
  [graphics list](docs/graphics.md)). `gx_copies` tests them.
- A frame can make 24 copies of the picture instead of 8.
- The agent guide documents the Work & Claims project board: statuses, claiming,
  and the `gh` commands to keep it in sync (`AGENTS.md`).
- Logic operations, a fixed destination alpha, and framebuffer formats without
  alpha (features 11, 14 and 15 of the [graphics list](docs/graphics.md)).
- Fog, and depth taken from a texture (features 12 and 13 of the
  [graphics list](docs/graphics.md)). `gx_pixel` tests all five.
- `sd:/vm_start.log` records each step of starting and closing the VM with its
  time, so that a hang there can be found.
- [Permissions](docs/configuration.md#permissions-on-the-wiis-sd-card) for the
  Wii's SD card: a program sees its own folder in `apps` and everything outside
  `apps`, and `sd:/wiiu/vm/permissions.yaml` can change that for each program.
  `sd:/sd_changes.txt` lists what a run changed and what was rejected.
- A small file manager for the Wii's SD card, `tools/wiiprogs/file_manager`: it
  copies, moves, renames and deletes, and makes folders. It stands in until one of
  the larger Wii file managers runs (issue #133). The release package holds it.

### Fixed

- Shapes whose vertices hold their normals directly are drawn; they were
  dropped, because the vertex was taken to be too short.
- Vertex colours in the 24-bit RGBA format have their channels in the right
  order; alpha was read as red.
- Release packages: the `.tar.gz` built on macOS no longer holds hidden `._` files.
  `package.sh` stops if the three archives do not hold the same files.
- Missing letters and flicker in menus that draw each letter as a texture
  (FCE Ultra RX): a frame can use 160 textures instead of 32, more of them are
  kept, and one that does not fit no longer empties the place of another.
- Textures drawn smaller than they are look smooth where the program asks for
  it; the filter bits were read in the wrong order, so they looked blocky.
- Shapes that asked for both blending and a logic operation were drawn without
  blending.
- The trap instructions `tw` and `twi` stop a program only when their condition
  holds. SuperTux Wii crashed at the first one; it now reaches its title screen.
- Copies of the picture that reach past its edge are made instead of refused.
  Neverball masks its shiny floors with them.
- Programs whose threads both use floating point no longer mix up their numbers:
  an instruction that needs floating point while it is off now takes the
  exception that loads the thread's registers. Neverball's ball vanished when its
  music changed the ball's rotation.
- Programs start much sooner on a Wii U when the Wii's SD card holds many files:
  the VM no longer looks up every file by its path (22 seconds for 2,800 files; now 1.4).
- Closing the VM with HOME while it is still starting no longer starts the shader
  compiler first, which could hang the console.
- A file that a program did not change is no longer written to the SD card again
  when the program saves another file next to it (Neverball: a 5 MB font).
- A program that uses draw sync no longer stops drawing for good on a Wii U:
  acknowledging one graphics interrupt also dropped the other (SuperTux Wii
  stopped after two pictures).
- The last picture stays on the screen of a Wii U while a program loads,
  instead of turning black after four retraces.

### Changed

- Drawing many textured or coloured vertices is faster: common formats take a
  direct path.
- A finished frame is handed to the screen without copying it.
- Textures are read again only where the program or a device wrote to memory, not
  after every texture invalidate. That check took 41% of the time in Tetwiis, 50%
  in Hexaswiiper and 66% in FCE Ultra RX on a Wii U.
- Shapes without a size are left out. FCE Ultra RX draws each space as one, with a
  texture that looked 4 MB large.

## [0.4.1] - 2026-12-26 (preview)

A graphical menu that shows how well each app runs. Aroma's plugin menu and
screenshots work in it, and a screenshot no longer exits the program. Release
notes: [docs/releases/0.4.1.md](docs/releases/0.4.1.md).

### Added

- [Graphics list](docs/graphics.md): the 20 graphics features still missing or
  switched off, which programs use them and the goal for 0.5.0.
- `tucuxi_ui` in `lib/`: 2D shapes, images and text for menus, drawn with GX2
  (ADR 0018).
- Launcher: each app shows how well it runs (Runs, Boots, Broken or Untested)
  and its speed, from <https://compat.tucuxi-emu.app>. The details add the
  tested Tucuxi version and notes. The list is downloaded when the menu opens
  and kept on the SD card for use without a network.

### Changed

- Launcher: a graphical menu, laid out like the Homebrew Channel's list, on
  the TV and the GamePad. Rows show each app's icon, name, version, author and
  short description; A opens the details with the long description, where A
  starts the app, and + starts it from the list. The left stick, held buttons
  and the GamePad's touchscreen work too. Runs on a Wii U.
- Documentation: brought up to date with 0.4.0 and the graphical menu. The
  to-do list is grouped by milestone, the phase plans say what was decided
  differently since, and the READMEs of `cpu/`, `gxToGx2/`, `lib/` and the test
  programs describe what they do now.
- README: new screenshots, and what Tucuxi does and how to try it come first.
  The technical table moved to [what works, in detail](docs/what-works.md).

### Fixed

- The GamePad's TV button no longer sends HOME when it is held with another
  button, so taking a screenshot with Aroma's plugin (TV and left) does not exit
  the program or open its menu. TV alone sends HOME when it is let go.
- Aroma's plugin menu and screenshots work in the launcher. Both hook into GX2,
  which the menu of 0.4.0 did not use (issue #132).

## [0.4.0] - 2026-12-22 (preview)

Much more homebrew is playable, with sound: 16 of the 20 programs on the
[homebrew list](docs/homebrew.md) are usable on a Wii U. Programs run several
times faster, and the pointer, tilt and Nunchuk work. Release notes:
[docs/releases/0.4.0.md](docs/releases/0.4.0.md).

### Added

- A release plan in the roadmap (homebrew in 0.4.0, speed in 0.5.0, then
  retail software) and a draft [homebrew list](docs/homebrew.md): 20 programs
  with ratings, of which 15 must be usable on a Wii U for 0.4.0.
- The Wii Remote's pointer. The virtual remote reports infrared dots in the
  basic and extended formats once the guest has turned the camera on. On the
  Wii U they come from a real Wii Remote's camera or from the GamePad's
  touchscreen: touch the picture to point there, or beside it to point away
  (ADR 0014). R and ZR are now also A and B. `run_guest` takes
  `WII_WPAD_POINTER=<x>,<y>`.
- Homebrew's sound programs. libogc's two DSP mixers, ASND and AESND, are
  emulated (ADR 0015), so voices play, end and call back as they should.
  Tetwiis no longer hangs on Play. `run_guest` records the sound with
  `WII_AUDIO_DUMP=<file.wav>`.
- Sound on the Wii U. The guest's audio DMA plays on the TV and the GamePad
  through a buffer of about 100 ms (`vm/audio.h`). The sound of a guest below
  full speed is stretched at the same pitch, so it has no gaps down to about
  a third of full speed.
- A profiler for the recompiler on the Wii U. A thread on core 2 samples what
  the guest's core is doing about 1000 times a second, and `vm_test` writes
  the shares, in total and for every 10 seconds, with the busiest blocks to
  `sd:/vm_profile.txt`.
- The GamePad's tilt as the Wii Remote's. `wpad_test` shows the acceleration,
  roll, pitch and pointer.
- Textures copied from the screen (`GX_CopyTex`), in RGB565, RGB5A3 and RGBA8
  at full size. The renderer draws the frame off the screen and keeps the
  copied part as a texture until the guest writes another image to its
  address. A frame with such a copy is no longer dropped when the next one
  finishes before it is shown. Wii-Tac-Toe makes its board this way.
- The Nunchuk. The virtual Wii Remote identifies one, reports its stick,
  accelerometer and C and Z buttons, and tells the guest when it is plugged
  in or pulled out. On the Wii U it comes from a real Nunchuk. `run_guest`
  takes `WII_WPAD_NUNCHUK=<x>,<y>[,<buttons>[,<n>]]`. WiiDoom can be played
  with it on the host.
- A [settings file](docs/configuration.md), `sd:/wiiu/vm/config.ini`, that
  says what the GamePad's buttons and sticks do, and whether the Wii Remote is
  held upright or sideways. `vm_test` writes one with the defaults when there
  is none, and reports mistakes in it in `vm_test.txt`. By default the left
  stick, L and ZL are now a Nunchuk's stick, C and Z, and the right stick is a
  second D-pad (ADR 0017). The GamePad's TV button is also HOME for a real Wii
  Remote, whose own HOME button opens the Wii U's menu.
- Launcher: any paired Wii Remote works the menu, with the same buttons as
  the GamePad.

### Changed

- The recompiler runs the rest of the common integer instructions natively
  (`mulhw`, `rlwimi`, `sraw`, `extsh`, `addic`, `addc`, ...), and the indexed
  update forms (`lwzux`, `lbzux`, `stbux`, ...) no longer end a block.
- Guest loads and stores to MEM1 and MEM2 find their host address with two
  compares and move whole words, instead of a search through every window and
  a loop over the bytes. The interpreter takes about 31% less time on a Mac.
- Recompiled blocks load and store aligned RAM themselves, through a table of
  8 MiB pages, integer and scalar FP; only MMIO, unaligned and unmapped
  accesses call a helper.
- Recompiled blocks run scalar floating point (`fadds`, `fmadd`, `frsp`,
  `fctiwz`, `fcmpu`, `stfiwx`, ...) on the console's own FPU, except record
  forms and the reciprocal estimates. In 660 million instructions of Tetwiis
  80% fewer go through the interpreter.
- The Wii U redraws its screens when there is a new picture, or every eighth
  refresh, not every refresh: drawing takes time from the guest.
  `vm_test.txt` counts the refreshes saved (`redraws_skipped`).
- Guest writes to the GX write-gather pipe are appended to the capture buffer
  directly instead of going through MMIO dispatch.
- With the recompiler, devices are ticked only when one has work (a deadline,
  a register access, input), not before every chain of blocks: 91-98% fewer
  ticks in five programs. `WII_TICK_CHECK=1` with `WII_RECOMP_SIM=1` runs the
  skipped ticks and reports any that would have changed something.
- Recompiled blocks run paired-single arithmetic, moves, merges and selects on
  the console's FPU, and `psq_l`/`psq_st` of floats in RAM as plain loads and
  stores. Compares, estimates and integer types stay with the interpreter.
- The recompiler goes straight from one block to the next through indirect
  branches (`blr`, `bctr`, `bctrl` and the conditional forms) with a table of
  recent targets, instead of returning to the dispatcher at each. Flappy
  Wii's gameplay returns 11 times less often, Tetwiis 3 times less.
- `adde`, `subfe`, `addze`, `addme`, `subfze` and `subfme` are recompiled
  natively, and so are indexed loads with update that load their own index
  (`lhaux r9,r7,r9`). They took 19% of Wii-Tac-Toe's time.
- Recompiled blocks keep guest GPRs and the chain budget in host registers and
  branch on the host's CR0 after a compare: 15-31% fewer host instructions per
  guest instruction in five programs, counted by `WII_RECOMP_SIM`.
- `vm_test` decodes the guest's GX commands on core 0 (ADR 0016), and
  `run_guest` can do the same with `WII_GX_THREAD`. A large primitive that has
  only partly arrived is no longer examined again on every tick.
- Compiling a block flushes and invalidates the new code only, not all code
  compiled so far.
- `vm_test.txt` reports the guest's speed against a real Wii (`speed`), time
  spent compiling (`compile_ms`), decoding textures and drawing.

### Fixed

- The picture's shape. On a 16:9 TV the guest's 4:3 picture was stretched over
  the whole screen, and on both screens the 48 lines of the EFB that programs
  do not show took up space at the bottom. The picture is now 4:3 in the
  middle, or the whole screen on a TV set to 4:3, and the TV is drawn at its
  own resolution instead of being enlarged from 640x528.
- GX commands `0x44` (metrics) and `0x48` (invalidate vertex cache) are one
  byte. The decoder skipped four more bytes, so a program lost part of the
  command behind each one; SuperTux's and Neverball's command streams went
  out of step and nothing more was drawn.
- Single-precision results (`fadds`, `fmuls`, `fres`, `frsp`, ...) go to both
  halves of a paired-single register, as on Broadway. The second half kept
  its old value, which libogc's rotation matrices then stored: Wii-Tac-Toe's
  pictures were slanted and cut off.
- The audio DMA runs at 48 kHz when the guest asks for it, not always at
  32 kHz, and the idle skip no longer jumps over its interrupts.
- The accelerometer is reported against its calibration. A remote at rest
  read about -5 g on every axis from the GamePad, and a real remote's values
  had no zero point; now it reads 1 g upwards. `WII_WPAD_ACCEL` takes values
  relative to 0 g, 104 for 1 g.
- FPSCR details that differed from the architecture: the result class (FPRF)
  codes, the places of VXSOFT, VXSQRT and VXCVI, `fcmpu`/`fcmpo` (they set
  FPCC and no longer copy XER[SO] into the CR field), and `fmr`, `fneg`,
  `fabs`, `fnabs` and `fsel`, which leave the FPSCR alone. `mtfsfi` works.
- Paired-single moves, merges and `ps_sel` leave the FPSCR alone too, and the
  indexed `psq_lx`/`psq_stx` forms work with W=1 and with GQRs other than 0.
- Interpreted `rlwimi.` sets CR0, and a recompiled `blr` ignores the low two
  bits of LR.
- TEV registers, konst colours and alpha test references reach the shader in
  the GPU's byte order. The uniform block was copied as the CPU holds it, so
  every value but 0 and -1 was wrong: with a reference of 127 no pixel passed
  the alpha test, which is how ClassiCube draws its world.
- A new texture no longer lands on top of others. The renderer put it in the
  first freed place without checking that it fit there; places are now chosen
  by `gx/arena.h`, which knows the size of every gap.
- A picture the guest redraws in place is shown again. Decoded textures were
  kept for good, so a program that draws into one texture and calls
  `GX_InvalidateTexAll` (SDL does) stayed on its first frame; WiiDoom's is
  black. After an invalidate (BP `0x66`) the texels are compared, and a
  changed image is decoded again.
- The SD card works in programs built with current libogc (SnakeWii, 240p Test
  Suite). It checks its buffers against the end of MEM1 in low memory
  (`0x80003108`), which was 0.
- Time that current libogc's idle thread spends napping (`mtmsr` with POW) is
  skipped, as the older `b .` loop's is.
- A picture ends when it is copied to the XFB, no longer at every draw done. A
  program that waits for the GPU between its draws showed only part of its
  picture (240p Test Suite: the last quad).
- A picture that is replaced before the next retrace is no longer shown.
  GRRLIB programs that draw off screen flashed the off-screen picture.
- The GX decoder works out a draw's state and its vertex format only after a
  register changed, not for every primitive and vertex. Programs that draw many
  small shapes (Wii Static) spent most of their time there.

## [0.3.0] - 2026-12-21 (preview)

Homebrew has an SD card and a network connection on the Wii U, starts from a
menu, and can be downloaded with the included LibreShop. A release is now one
SD card package. Release notes:
[docs/releases/0.3.0.md](docs/releases/0.3.0.md).

### Added

- IOS networking on the host VM: `/dev/net/ncd/manage` reports the link up
  and the interface MAC, `/dev/net/kd/request` accepts NWC24 startup, and
  `/dev/net/ip/top` serves TCP and UDP sockets (`SO_SOCKET`, bind, connect,
  listen, accept, sendto, recvfrom, shutdown, fcntl, setsockopt, address
  lookups) plus the `SO_GETINTERFACEOPT` table `if_config()` reads. The
  libogc startup chain and `if_config()` complete, and `run_guest` prints the
  address it presents to the guest. Sockets are host-backed and nonblocking
  (ADR 0011); `poll` with timeouts is not modelled yet, and `/dev/net/wd`
  stays closed. Host tests cover the startup
  chain, TCP loopback listen/accept/send/recv, UDP source addressing and close
  cleanup; a libogc fixture runs the same chain through `net_init_async()`
  plus a TCP echo.
- Networking on the Wii U. The Wii U build now uses the same socket backend
  as the host: wut's BSD calls over nsysnet, which start the socket library
  and the console's network connection before `main`; the address comes
  from nn::ac (`ACGetAssignedAddress`; the guest sees a /24 and no
  gateway). On a retail Wii U, LibreShop initializes its network and shows
  the console's address, and the `net_probe` fixture completes its TCP
  echo over loopback.
- The front SD card. `/dev/sdio/slot0` holds a FAT32 card built from a host
  folder, `sd:/wiiu/vm/sd/` on the Wii U (vm_test and the launcher) or
  `WII_SD_ROOT` for `run_guest`, so homebrew finds `sd:/apps` and its own
  files as on a Wii. File data is read from the folder on demand; the
  guest's writes stay in memory and are written back when it exits (HOME
  on the Wii U): new and changed files, new directories, and removals.
  libogc's SD driver and libfat mount, read, write, rename and delete
  through it (ADR 0012).
- Host name lookups for the guest: `SO_GETHOSTBYNAME` resolves through the
  host's resolver, laid out as libogc's `net_gethostbyname()` expects.
- Homebrew Channel style apps: the launcher lists the apps in the guest's
  `sd:/apps/<folder>/boot.dol` (or `boot.elf`), named from `meta.xml`, and
  starts each with the Channel's `argv` (`sd:/apps/<folder>/boot.dol` plus
  the `<arguments>`), written into libogc's `_arg` record. `run_guest` takes
  a command line in `WII_ARGV`. Fixture: `cpu/tests/guest/argv_probe`.

### Changed

- The launcher is now only a menu (ADR 0013). For the chosen program it
  writes `sd:/wiiu/vm/launch.txt` (the program, its argv and where to
  return) and starts `vm_test` through Aroma's RPX loader; `vm_test` runs
  it and starts the launcher again when it stops. Programs started from the
  menu get everything `vm_test` has (GamePad, HOME, shader store), each run
  is a fresh process, and the launcher no longer contains the VM (100 KB
  instead of 3 MB).
- Releases are one SD card package (`tools/release/package.sh`,
  `docs/releases/README.md`): `tucuxi-<version>` as `.zip`, `.7z` and
  `.tar.gz`, holding `wiiu/apps` with the launcher ("Tucuxi") and
  `vm_test` ("Tucuxi VM"), the sample programs, LibreShop 0.2 on the
  guest's SD card with its licence and source, and the install guide
  (`docs/install.md`). Extracting it onto the card installs or updates
  Tucuxi. `vm_test` now shows as "Tucuxi VM" on the Wii U Menu, and the
  launcher as "Tucuxi".
- The GamePad's TV button is the Wii Remote's HOME while a program runs in
  `vm_test`, so programs can exit by themselves; the system's TV remote menu
  is off until `vm_test` leaves. LibreShop closes the files it extracts only
  when it exits, so apps it installed could be left with empty files. The
  GamePad's own HOME still opens the Wii U HOME Menu.

### Fixed

- The Wii U recompiler no longer slows to about 0.1 MIPS once its block
  cache fills. The cache stopped compiling at 4,096 blocks, and its lookup
  table, as large as the cache, then probed every bucket on each miss. It
  now holds 16,384 blocks with twice as many buckets, and a full cache is
  emptied and refilled. The result file's `recomp` line counts `flushes`.
  Larger homebrew (a Tetris game and a CHIP-8 interpreter) need more than
  5,000 blocks and stayed on a blue screen.
- `addic` reads r0 when rA is 0. It took rA = 0 as the literal 0, the rule
  for `addi` and address forms only, so `lis r0` / `addic rD, r0` built a
  wrong value. A homebrew Tetris game faulted on such a pointer during
  start-up and then looped in libogc's reset; it now draws.
- Back-to-back GX draws of the same list primitive (quads, triangles, lines
  or points) with the same state are joined into one frame draw, unless an
  EFB copy falls between them. A frame holds 512 draws, and homebrew that
  draws one quad per `GX_Begin` lost the rest: Wii Static draws about
  87,000 quads a frame and showed a 4-pixel strip of its noise. The
  16,384-vertex pool is now the limit (about 4,000 quads, a 24-pixel strip).
- A frame holds 393,216 vertices instead of 16,384, so Wii Static shows its
  whole screen of noise on the Wii U. A frame vertex is now its position and
  colour (20 bytes instead of 116); texture coordinates are packed per draw,
  only the sets its state generates, and the renderer binds each draw's part
  with that stride. A frame takes 13.3 MB. The packet format is unchanged.
- The guest thread runs one priority step below the thread that starts it.
  With the recompiler it shares core 1 with the main thread, at the same
  priority, and a guest slower than real time never sleeps: the main
  thread, which reads the GamePad (HOME), runs ProcUI and presents, got
  the CPU only when the scheduler switched to it. Under Wii Static the main
  loop read the GamePad about 33 times a second, and one run stopped
  answering, HOME included. It now reads it about 57 times a second, with
  the same guest speed (5.3 MIPS).
- IOS replies arrive 20 us after the request instead of at once, and the
  idle skip stops at the next reply. libogc's blocking `net_init()` starts
  its nine-request chain and then sleeps on the queue the last callback
  wakes; our replies were so fast that the callback ran first and the guest
  slept for ever. LibreShop now gets past "Initializing network" and shows
  its IP address.
- Sockets behave as on IOS: they start blocking, and a `connect`, `accept`,
  `sendto` or `recvfrom` on a blocking socket gets its reply when it
  completes instead of `EAGAIN`/`EINPROGRESS`. `fcntl(F_GETFL)` reports the
  mode the guest set. LibreShop now downloads its repository and installs
  apps.
- SD transfers over 128 KiB are no longer refused. libogc sends a
  32-byte-aligned buffer of any size as one command, so files LibreShop
  extracted were left empty.
- Host sockets keep a 4 MiB receive buffer on desktop hosts. With the
  default one, a guest reading slowly got its download cut off by a reset
  from some servers (LibreShop's zip archives). Not on the Wii U, whose
  socket library has a small shared buffer pool.
- Launcher: pressing HOME after a run crashed the console. WHBGfx's ProcUI
  callbacks stayed registered after `WHBGfxShutdown()`, the menu's screen
  buffers were freed from the wrong heap, and on exit the menu wrote the
  display registers after ProcUI had released the foreground. The menu now
  keeps its own release/acquire callbacks, as WHBLogConsole does.
- Launcher: the GamePad now drives the guest's Wii Remote while a program
  runs, as in vm_test (LibreShop reached its menu and then ignored every
  button), and apps from `sd:/apps` run until they exit instead of
  stopping after 4 billion instructions.
- vIOS reads every connected TCP socket into its own buffer as data
  arrives, as IOS does, instead of leaving it in the host socket until the
  guest calls `recv`. The OSC repository server resets a connection that
  reads too slowly, some 50 ms after closing it. The data had all arrived,
  but the reset reached LibreShop as a failed download, and it skipped
  extracting the app. Data that arrived before a reset now reaches the guest
  first, and reading ahead makes the reset much less likely to be seen.
- Programs that call `exit()` return instead of looping for ever. libogc
  jumps to the Homebrew Channel's stub (`STUBHAXX` at 0x80001804), which was
  missing, so LibreShop froze on leaving. The boot information now has a
  stub that ends the run with the exit `sc`.

## [0.2.1] - 2026-12-18 (preview)

A small update to 0.2.0: libogc homebrew from outside the project runs on a
retail Wii U, programs have no instruction limit, and console programs show
on the TV again. Release notes:
[docs/releases/0.2.1.md](docs/releases/0.2.1.md).

### Changed

- `sc` ends a run only when it is an exit: r0 holds `WII_SC_EXIT_MARKER`
  (`0x54554358`, "TUCX"), or the guest has no handler at the system call
  vector. Every other `sc` goes to the guest, on the host (`run_guest`) and
  on the Wii U (`vm_machine_start`). libogc's `DCFlushRange` and the SDK
  sync the hardware through `sc`, so homebrew used to stop at a green screen
  about 640,000 instructions in; BetterPii now prints pi on a Wii U. The
  fixtures set the marker before their exit `sc`; the assembly programs,
  which report through r3 and install no handler, are unchanged.
  `wii_cpu_set_sc_exit()` selects the mode; `WII_SC_HALT=0` still delivers
  every `sc`, and `WII_SC_HALT=1` halts at any `sc` as before.
- `vm_test` no longer stops the guest after 4 billion instructions (under
  three minutes at the bench's 23 MIPS); a program runs until it exits or
  HOME stops it.

### Fixed

- XFB pictures (console programs such as `console_demo` and `wpad_test`)
  show on the TV again, not only on the GamePad. Since the offscreen EFB in
  0.2.0, `vm_display_present` scanned the EFB out to the TV on every
  refresh, covering the XFB picture just drawn there; it now does that only
  when the TV drew from the renderer.

## [0.2.0] - 2026-12-18 (preview)

The second preview: GamePad input reaches Wii programs on the Wii U,
textures and TEV reach the screen, and a WiiWare title boots on the host VM.
Release notes:
[docs/releases/0.2.0.md](docs/releases/0.2.0.md).

### Added

- `gx_efb_copy`: a libogc fixture that copies a 64x64 EFB region to a texture
  mid-frame, then copies the full EFB to the XFB, emitting both copy types in
  one frame.

- EFB copy capture: `gx_bp_efb_copy()` decodes BP 0x49-0x52 (source
  rectangle, destination address/stride, format, clear colour and flags), and
  `gx_frame.copies` records each copy with the draw index it followed.
  `run_guest` prints them. ADR 0010 chooses an offscreen 640x528 EFB and
  texture aliases for the renderer follow-up.
- An application icon. `vm_test.wuhb` and `launcher.wuhb` show it in the Wii U
  Menu (`tools/wiiuprogs/meta/icon.png`, 128x128), and the README shows it
  with a link to the project website, <https://dev.tucuxi-emu.app>. The icon
  is adapted from a CC BY 2.0 photograph; `THIRD_PARTY.md` credits it.
- GX texture mip levels: `gx_texture_level_size()`,
  `gx_texture_level_bytes()`, `gx_texture_level_offset()` and
  `gx_texture_decode_level()` decode any level from a GX image's tiled
  layout, with the offsets each padded level takes. Host tests cover an
  RGBA8 chain's sizes, offsets and level-1 texels (issue #8). Texture upload
  still generates its pyramid from level 0.
- `gx_libogc_textured_spin`: the textured fixture as a 600-frame animation,
  two rotating triangles showing the RGB5A3 and CI8/TLUT textures through
  TEV `GX_MODULATE`. It gives a Wii U or Cemu run long enough to see the
  textures and check `fallback_draws=0` in `sd:/vm_shaders.txt`.
- GamePad buttons drive the guest's Wii Remote. `vm_test` attaches a virtual
  Wii Remote in slot 0 and passes the GamePad's buttons to it (D-pad, A, B,
  X as 1, Y as 2, + and -; no HOME, no motion) through
  `vm_wpad_set_gamepad()`. A real Wii Remote on channel 0 takes the slot
  instead.
- `wpad_test`, a libogc guest that pairs with a Wii Remote and shows each
  button of remote 1 lit while held, with press counts and the raw mask
  (`tools/wiiprogs/wpad_test`). Copy it to `sd:/wiiu/vm/test.dol` to check
  GamePad input on the Wii U.
- Idle skipping. When a guest waits for an interrupt in a branch-to-self
  loop (libogc's idle thread), the CPU moves the timebase straight to the
  next retrace instead of running one instruction per tick
  (`wii_cpu_set_idle()`, `wii_vi_next_event()`); recompiled blocks stop
  before that branch so the interpreter can skip it. On the Wii U the guest
  thread then sleeps to stay in step with real time, so a light guest uses
  little CPU and input reaches it within a frame. `run_guest` skips with
  `WII_IDLE_SKIP=1`.
- `tools/wad.py` shows a WAD's title, IOS and contents, and installs it into
  a host NAND directory the way ES does: decrypted contents under
  `title/<hi>/<lo>/content/`, shared contents in `shared1/` with
  `content.map`, the ticket and a `data/` directory. Every content is checked
  against the TMD's SHA-1 before anything is written. The Wii common key is
  read at run time from the user's own `otp.bin`, BootMii `keys.bin` or a
  16-byte file; the repository contains no key.
- The interpreter runs the X-form load and store with update instructions
  it lacked: `lwzux`, `lbzux`, `lhzux`, `lhaux`, `stbux` and `sthux`.
- `run_guest` delivers `sc` to the guest as a system call with
  `WII_SC_HALT=0`. Retail titles use `sc` for the SDK's hardware sync; the
  test fixtures still exit through it by default.
- vIOS serves the ES content calls for the title the guest runs as:
  `OpenContent`, `ReadContent`, `SeekContent` and `CloseContent` read the
  installed contents from the NAND (shared ones through
  `/shared1/content.map`), and `GetDataDir` names the title's data
  directory. `GetTitleId` reports that title; `wii_ios_set_title()` sets it
  (the default is still the System Menu).
- `run_guest` runs the guest as the title whose NAND directory holds the
  program (`.../title/<hi>/<lo>/content/<id>.app`), or as `WII_TITLE_ID`,
  so ES serves that title's contents.
- A serial interface (SI) model with nothing connected to the GameCube
  controller ports (`cpu/src/si.c`), as on a vWii. Every transfer completes
  at once with "no response" and raises the SI interrupt, so the SDK's
  controller-port setup (`PADReset`/`PADSync`) finishes instead of
  waiting forever. `run_guest` and the Wii U machine attach it.
- Broadway's instruction cache in the interpreter (32 KB, 8 ways of 32-byte
  lines, pseudo-LRU, physically tagged). With HID0[ICE] set, fetches go
  through it, and code stored to memory runs only after `icbi`, a flash
  invalidate or an eviction, as on hardware. A WiiWare boot program that
  clears its own memory from cached code now reaches the game. Fetches from
  the cache are also faster: about 13% on `console_demo`.
- Broadway's locked cache: with HID2[LCE] set, 16 KB of scratch memory
  appears at 0xE0000000 for loads, stores and `dcbz_l`, and the DMA_U/DMA_L
  registers copy lines between it and main memory. Titles that use the SDK's
  `LCEnable` no longer fault.
- `/dev/stm/immediate` and `/dev/stm/eventhook`. The SDK's event hook waits
  until a power or reset event (`wii_ios_stm_event`) or until it is released,
  instead of failing at once, which made SDK titles panic in
  `OSStateTM.c`. Other immediate calls (LEDs, dimming, idle) succeed.
- An audio interface placeholder (`cpu/src/ai.c`): the AI registers at
  0xCD006C00 and a sample counter that runs from the timebase while playback
  is on (48 or 32 kHz). No sound and no AI interrupt yet; it lets the SDK's
  audio start-up finish.
- DSP high-level emulation of the mailbox protocol (`cpu/src/dsp.c`): the
  boot ROM's greeting and microcode upload, the init code's greeting, and an
  AX-style microcode that greets, answers resume and yields after each command
  list, with DSP interrupts. Audio DMA raises its block interrupt every frame
  at 32 kHz.
- `wii_nand_register_remote()` pairs a remote with the emulated console the
  way a sync does: it adds the remote to SYSCONF `BT.DINF` (the registered
  list and the active slot) in the emulator's own NAND, so SDK titles accept
  it when it reconnects.
- The virtual Wii Remote reconnects as a paired remote does, which SDK titles
  expect: once the host turns page scan on, it pages the console (HCI
  Connection Request), then opens HID control and interrupt itself. A refusal
  stops it paging until it is re-enabled. `run_guest` and the Wii U build
  register it in SYSCONF, and the controller holds its link key.
- The controller answers Read Remote Version Information, Read Remote
  Supported Features, Sniff Mode and Change Connection Packet Type, and Reject
  Connection Request.
- Wii Remote reports follow the report mode exactly (0x30 to 0x37, no IR
  object is 0xFF), and continuous mode reports every 10 ms of guest time.
  Memory reads come back in 16-byte 0x21 reports, with error 8 past the end
  of EEPROM and error 7 for a missing extension.
- DSP AX command lists run. `cpu/src/ax.c` reads the list and its parameter
  blocks from guest memory, decodes PCM16, PCM8 and ADPCM voices, applies
  volume ramps, linear sample-rate conversion, low-pass and biquad filters,
  and mixes the main, auxiliary and Wiimote buses. An OUTPUT command writes
  the interleaved 3 ms frame and sends DSP_SYNC. The uploaded microcode's
  Ector hash selects the AXWii parameter-block layout, including the older
  per-millisecond update records; GameCube AX lists are recognised but not
  executed yet. A WiiWare title runs 236 lists and 22,656 parameter blocks
  with no unknown commands.
- `run_guest` takes `WII_WPAD_PRESS=<mask>@<steps>[,...]`, which changes a
  Wii Remote slot's buttons part-way through a run so a press and release
  can be tested (`wii_wpad_schedule_parse` and `wii_wpad_schedule_apply`).
- `tools/wbfs.py`: inspect a Wii disc in a WBFS container without a key
  (header, sparse map, system area, partition table, ticket/TMD and the H3
  check), and with the user's own common key decrypt the game partition and
  extract `boot.bin`, `bi2.bin`, `apploader.img`, `main.dol` and `fst.bin`.
  Tests build a synthetic WBFS with a made-up key. `docs/disc-images.md`
  documents the format, the retail boot path, the current `/dev/di` gap and
  the procedure for booting a disc image.
- `tools/wbfs.py extract` reads the boot header's FST size in 4-byte words,
  so the extracted `fst.bin` is complete. The Skyward Sword case study now
  records the decrypted DOL, FST and apploader, the one movie file that
  overlaps the image's zero region, and the host VM's arena and `sc` boot
  failures.

### Changed

- `vm_test.wuhb` appears in the Wii U Menu as **Tucuxi** instead of
  `vm_test`. The file name is unchanged.
- GX frames render into an offscreen 640x528 EFB with a depth buffer. The TV
  image is presented with `GX2CopyColorBufferToScanBuffer()` after both
  screens' render blocks; the GamePad keeps the direct target path until its
  EFB-sized scan copy is supported.
- The timebase and decrementer advance once per 8 instructions
  (`WII_CPU_INSTRUCTIONS_PER_TICK`) instead of once per instruction, closer to
  Broadway's one tick per 12 core cycles. The interpreter, the Wii U
  recompiler and the recompiler simulator share `wii_cpu_advance()`. Guests
  get about 8 times more instructions between timer and video events; a
  WiiWare title with a 1 ms alarm no longer spends all its time in interrupts.
  Fixtures run 8 times as many instructions per VI frame.
- Idle skipping also recognises the SDK's idle loop, which polls a word in
  RAM until an interrupt handler sets it (`lwz`, compare with 0, branch back;
  `wii_cpu_idle_poll_loop()`), not only libogc's `b .`. The recompiler leaves
  that loop to the interpreter. A WiiWare title idles about two thirds of the
  time: over 3 billion instructions it now covers about 18 guest seconds
  instead of 6, drawing 1066 frames instead of 331.

### Fixed

- GX fixed-point normals are scaled: s8 normals divide by 64 and s16 normals
  by 16384, as hardware and Dolphin do, for both direct and indexed
  attributes. Before, the VAT normal description left the fraction at zero,
  so normals arrived 64 or 16384 times too large (issue #7).
- The GX2 renderer indexes its texture array by the texture cache slot a
  frame's build assigned each image, not by the image's position in the
  frame's list. The two can differ when the cache reuses slots, which made a
  draw bind another image or the white fallback. `held_texture()` also
  compares the cache entry's key, so a slot reused for a different image is
  never mistaken for the sampled one.
- `prepare_texture()` keeps the old GX2 image when it reuses a slot:
  `describe_texture()` cleared the texture struct first, so the reuse path
  returned a NULL image (a crash in `fill_rows()`) and the replace path
  leaked the old arena block. Texture upload now writes level 0 only; the
  previous mip code wrote levels past `surface.imageSize` with
  `surface.mipmaps` unset, which could corrupt or crash sampling.
- The GX2 renderer uses the frame builder's texture cache instead of a
  private one that never received entries. Cached images now stay bound
  across frames instead of becoming the white fallback after frame 1, and
  dropping a slot makes the next frame decode it again.
- That shared texture cache is guarded by a mutex between the guest thread's
  frame decode and the renderer's upload, so the two cannot change its slots
  at the same time.
- The texture arena's bump allocation accepted an aligned offset only when
  it was below the old water mark, so every upload after the first failed,
  evicted the previous image and reused its block. The check now rejects
  only overflow and sizes past the arena; `gx_libogc_textured_spin` shows
  both its RGB5A3 checkerboard and its CI8/TLUT ramp in Cemu.
- TEV shader fixes from the same audit: the alpha test now reads the raw
  alpha before the blending remap turns 1 into 0, a zero texture q samples
  `s,t` instead of dividing by zero, and a stage naming a texgen that is not
  enabled uses coordinate 0 as GX does.
- GX minification filtering reads the right bits: bit 0 selects linear for
  the base filter, and GX's min-filter values 2/3/4/5 map to point/linear mip
  filtering through `GX2InitSamplerZMFilter()`. `GX_LINEAR` no longer
  minifies as nearest.
- `wii_bt_remote_init()` copied 6 bytes from the 3-byte Nintendo OUI when
  setting the virtual remote's address, reading past the array. GCC's
  `-Werror=stringop-overread` rejects it, so the Linux CI build had failed on
  `main` since 2026-12-14. Only the OUI is copied now; the address is
  unchanged.
- Wii Remote reports put the core button bytes the wrong way round: a
  guest pressing A saw D-pad up. `cpu/src/bt_remote.c` now converts the
  model's Wii U/SDK button mask to the remote's wire layout, and places the
  accelerometer's low bits where the remote does.
- `vm_test` built with the recompiler froze the console on exit. The guest
  thread shares core 1 with the shader compile thread in that layout and
  starved it, so the compile thread only began loading CafeGLSL at exit and
  never finished. The compile thread now runs on core 2 when the guest is on
  core 1.
- The DOL loader rejected a channel's NAND boot program: its entry point is
  physical (it starts with translation off) and its BSS overlaps its own
  data section, which zeroing after the copy then erased. A physical entry
  in MEM1 or MEM2 is now accepted, and BSS is cleared before the sections
  are copied.
- Only the IPC and GPIO registers of the 0xCD800000 Hollywood block were
  mapped, so any other register there (a channel's boot program sets
  0xCD800018) took a DSI on the host. The whole block now reaches the MMIO
  handler, and unmodelled registers read as zero as on the Wii U build.
- When a guest set the timebase forward (the SDK loads it from the RTC at
  boot), the VI replayed every display interrupt of the skipped time, one
  at a time: billions of loop iterations. The VI now moves its beam by whole
  frames past such a jump, since its own clock never saw that time.
- `run_guest` started guests without the low-memory boot information the
  Wii U build writes (arena bounds, IPC buffer, IOS version). Retail SDK
  code takes its MEM2 arena from it, so a WiiWare boot program failed its
  first allocation and hung. `run_guest` now writes it too; `WII_GAME_ID`
  sets the game ID.
- An IOS acknowledgement posted while the guest was still in its reply
  handler was lost: the handler's next PPCCTRL write (X2) overwrote Y2 and
  cleared the interrupt. Retail SDK code then never sent its next request.
  Y2 now stays set, with its interrupt, until the guest clears it.
- `divw` and `divwu` by zero stopped the guest as an invalid instruction.
  The 750CL does not trap there; rD is now 0 (-1 for a negative `divw`
  dividend) and the guest continues.
- `/dev/di` refused Inquiry without a disc image, and answered it with
  zeros with one. The drive answers Inquiry either way; vIOS now returns a
  real drive's revision, device code and date, so channel loaders that
  check the drive before booting no longer show the disc error screen.
- Low memory reports the IOS the title runs under at both 0x80003140 and
  0x80003188, as IOS does when it starts. `run_guest` takes the IOS from the
  title's TMD and its revision from the installed IOS, or the latest one
  shipped. Titles no longer stop with ERROR #002.
- The IPC control register clears the reply (Y1) and acknowledge (Y2) bits
  only when they are written with 1, so a reply posted just before the
  guest clears Y2 or sends its next request is no longer lost. The Nintendo
  SDK's Bluetooth stack now gets past its first command.
- Writing 0 or a negative value to the decrementer raises the decrementer
  exception, as on hardware where DEC signals when its top bit turns on. The
  SDK writes 0 for an alarm that is already due; such alarms never fired, and
  every later alarm waited behind them.
- `addze`, `addme`, `subfze` and `subfme` read their operand from rA instead
  of rD. Code compiled from a signed divide by a power of two (`srawi` then
  `addze`) gave garbage whenever the two registers differed; the SDK's
  `VIConfigure` computed a zero picture width and stride this way.
- The Bluetooth controller never returned ACL buffers (Number Of Completed
  Packets), so a host stalled after 10 packets; SDK titles then dropped the
  remote after its LED report.
- The virtual remote addressed HID packets to its own L2CAP channel instead
  of the host's; it only worked when both sides picked the same identifiers.
- Wii Remote acknowledgements: output on the interrupt channel gets only a
  0x22 report (no HIDP handshake), memory writes are always acknowledged and
  other reports when their acknowledge bit is set.
- On a Wii U the TV showed no GX graphics, only the GamePad did. The
  offscreen EFB path cleared its buffers with `GX2ClearColor()` and
  `GX2ClearDepthStencilEx()`, which overwrite the GPU state on hardware (Cemu
  does not model this), then drew with that state. The renderer now keeps its
  own context state and sets it again after the clears, as
  `WHBGfxClearColor()` does.

## [0.1.0] - 2026-12-16 (preview)

The first preview. Unmodified libogc console homebrew runs on a retail Wii U
and shows its output on the TV and the GamePad, with guest code running
through a block recompiler. There is no guest input yet, GX programs draw
coloured geometry only, and running a program means copying it to
`sd:/wiiu/vm/test.dol` for the `vm_test` harness. Release notes:
[docs/releases/0.1.0.md](docs/releases/0.1.0.md).

### Added

- Virtual Wii Remote discovery and connection. `cpu/src/bt_remote.c` gives the
  emulated Bluetooth controller a remote with a Wii Remote address, class and
  name. It answers HCI Inquiry and Remote Name Request, so libogc's
  `WPAD_StartPairing` can find it, and completes Create/Accept Connection,
  authentication and encryption. L2CAP signalling opens SDP and the HID
  control and interrupt channels, negotiates the host's MTU and closes
  channels on request. Host tests cover enabled and disabled remotes, address
  matching, connection timeouts, disconnection, channel setup and refusal of
  a second channel for the same PSM. The remote speaks HIDP: it acknowledges
  output reports, answers status requests and EEPROM reads (accelerometer
  calibration at 0x16), accepts report modes 0x30/0x31/0x35 and streams
  button and accelerometer reports from the host input model when the state
  changes. The `wpad_pair` guest fixture drives libogc's own WPAD, wiiuse and
  libbte stack: `WPAD_StartPairing` finds the remote, `WPAD_Probe(0)` returns
  `WPAD_ERR_NONE`, and the guest reads the A button injected with
  `WII_WPAD_BUTTONS`. Verification is on the host; a retail Wii U run is next.

- Interpreter: Broadway's table-based `fres`, `frsqrte`, `ps_res` and
  `ps_rsqrte` estimates, bit for bit. The tables and interpolation match
  Dolphin's hardware-verified implementation; the previous exact reciprocals
  differed in the low mantissa bits. The estimate and arithmetic paths now
  raise the FPSCR sub-bits they can set (`VXSQRT`, `VXIDI`, `VXZDZ`, `VXIMZ`,
  `VXISI`, `VXVC`, `VXCVI`) instead of treating every NaN result as a
  signalling NaN, and `fcmpu` no longer raises exceptions.
- Interpreter: FPSCR enabled-exception traps. When an enabled exception
  (`VE`, `OE`, `UE`, `ZE` or `XE`) occurs and MSR[FE0] or MSR[FE1] is set, the
  interpreter takes the floating-point enabled-exception program interrupt;
  `FEX` is now the summary of enabled exceptions, not of all status bits.
- Interpreter: FPSCR overflow, underflow and inexact status for scalar and
  paired-single single-precision results (per lane for paired-single), and
  for double arithmetic using TwoSum and Dekker error-free transforms,
  including the fused multiply-add and multiply-subtract forms.
  Paired-single arithmetic now runs from double intermediates and records
  the invalid-operation and zero-divide exceptions each lane can raise.
- The first end-to-end Wii to Wii U graphics path. `vm_test`, built with the
  gxToGx2 submodule, runs a libogc GX program and draws its frames with GX2 on
  the TV and the GamePad. The pieces:
  - `wii_gpu` (`cpu/src/gpu.c`): the guest GX device. It handles pipe capture
    and live decoding, and follows display lists and indexed XF loads into
    guest memory. It models the PE finish and token interrupts with their
    acknowledgement, and builds frames that end at an XFB copy or at draw
    done. `run_guest` now uses it.
  - gxToGx2: an XF state shadow with the position transform (position
    matrix, projection, viewport, to clip space), clip-space frame building
    for any direct vertex format, and a GX2 frame renderer in `src/render`.
  - Packet version 2: whole frames in clip space. `run_guest` writes it with
    `WII_GX_PACKET`, and `gx2_replay` reads it. `gx2_replay`'s content is now a
    frame captured from `gx_libogc_triangle`, and `make_packet.py` is removed.
- `gx_libogc_spin`: a live GX test that draws 3,600 frames of a rotating
  triangle over a quad, then exits. `vm_test` paces the guest to one completed
  frame per display refresh. It ran on a retail Wii U (2026-12-13) with
  mapped guest memory, and its result file matched the host run exactly.
- Emulated Bluetooth dongle (ADR 0003). vIOS serves `/dev/usb/oh1/57e/305`
  with USB V0 control, interrupt and bulk transfers. `cpu/src/bt.c` answers
  libbte's HCI commands. The new `cpu/tests/guest/bte_init` fixture brings up
  libbte, and CI requires all four of its steps to succeed.
- `/dev/di` over a raw disc image (ISO or GCM). `cpu/src/di.c` opens the image
  and `cpu/src/ios.c` serves the retail command block ABI: Inquiry,
  ReadDiskID, Read, UnencryptedRead (system area), Seek, Reset,
  GetCoverStatus, GetLength and RequestError, with Dolphin's DI result codes.
  `WII_DISC_IMAGE` attaches an image to `run_guest`. Encrypted partition data
  and partition opening are not modelled yet.
- Interpreter: byte-reversed loads and stores (`lhbrx`, `lwbrx`, `sthbrx`,
  `stwbrx`).
- `gx_libogc_triangle`: a fixture that calls `GX_Init` and draws one
  triangle through the libogc GX API. It now runs to completion on the host:
  `GX_Init`, the draw, `GX_DrawDone` and a clean exit (see
  `docs/phase4-gx2.md`).
- Interpreter: Broadway paired-single quantized loads and stores (`psq_l`,
  `psq_lu`, `psq_st`, `psq_stu`) with GQR float, u8/s8 and u16/s16 types,
  scaling and store saturation; floating-point registers gained a ps1 slot,
  and `lfs` fills both slots.
- `run_guest` diagnostics: `WII_BREAK=<addr>[,<hit>]` stops at an address and
  dumps SRR0/SRR1/DAR/DSISR, GPRs, FPRs, CR and FPSCR; `WII_WATCH_GPR=<n>`
  reports every instruction that changes a GPR.
- Multi-agent workflow: `AGENTS.md` (read by Claude Code through `CLAUDE.md`
  and by Hermes) with worktree, claim and handoff rules;
  `tools/agent-worktree.sh` creates a per-agent worktree and branch with
  submodules; `tools/agent-claim.sh` keeps a local claim board shared by all
  worktrees.
- `run_guest` raises the pixel engine finish interrupt when the guest writes
  the draw-done register, so `GX_DrawDone` can return. Diagnostics:
  `WII_TRACE`, `WII_TRACE_IGNORE`, `WII_TRACE_CALLS`, `WII_WATCH`, a
  command histogram drawn from the live capture, and the first and last
  unimplemented instruction.
- `gxToGx2` host library: GX command processor state shadow with vertex
  sizing, a GX FIFO/display-list decoder with bounded list nesting and
  command budgets, and capture of write-gather pipe writes with a command
  histogram (50 host tests, run from `tools/check.sh`).
- `run_guest` attaches the GX capture hook and prints a command histogram
  per run.
- `gx_raw_triangle`: a guest-side CP/VAT/triangle stream fixture that reaches
  `sc`; the host capture and FIFO decoder produce a three-vertex primitive.
- `gx_vertex_decode`: converts a raw GX vertex's direct attributes (matrix
  indices, position, normal/tangent/binormal, colors, texture coordinates)
  into normalized floats with fixed-point and color-format handling.
- `gxToGx2` host tests now total 50 (decoder, capture, packet and vertex).
- `gx_draw_packet` and `gx_packet_builder`: normalize the first direct
  position/RGBA8 triangle into a host-testable draw packet.
- Big-endian packet serialization/deserialization and `WII_GX_PACKET` output;
  the captured packet is byte-identical to `gx2_replay`'s bundled asset.
- `gx2_replay`: a fixed-shader GX2 target that loads the serialized normalized
  triangle from content, built with the pinned devkitPro toolchain and
  verified visually on Cemu 2.6 (TV and GamePad).
- Broadway MMIO window extended to 0xCC010000 so the GX pipe at `0xCC008000`
  is reachable; the IOS dispatcher forwards other Broadway registers to an
  optional hook.
- CPU FPU arithmetic: double/single add, subtract, multiply, divide, fused
  multiply-add family, `fsel`, reciprocal estimates, unary operations,
  compares, `fctiw`/`fctiwz`, `mcrfs` and FPSCR status summaries; host tests
  cover the new paths.
- Host-side WPAD input model for four Wii Remote slots, including button
  edges, acceleration, IR pointer, extension buttons and battery state.
- Internal `/dev/wpad` vIOS probe and a libogc fixture that reads one report
  through the IPC mailbox. This is the host-model transport, not a claim of
  retail BTE/Bluetooth compatibility; see `docs/phase3.md`.
- Wii U `vm_test` backend that polls the native `padscore` WPAD API and feeds
  the same neutral input model. The target build is verified; hardware input
  behavior is not yet verified.
- Paired-single opcode-4 ALU support: arithmetic, scalar multiply/fused forms,
  sums, merges, select, unary operations, compares and reciprocal estimates,
  plus indexed quantized loads/stores. Host tests cover each family.
- Pinned devkitPro container build for the Wii Remote smoke test, with
  byte-identical rebuilds.
- Wii U GX2 triangle test built with wut and packaged as `.wuhb`.
- Retail hardware probes for the virtual-memory window and process privilege.
- CPU-side design: segment-table address translation, virtual supervisor, IOS
  service emulation and the execution-engine roadmap.
- Phase 1 host VM: guest memory map, DOL/ELF loaders, boot parameters and an
  integer interpreter, with 16 host tests and a devkitPPC guest fixture.
- Code standards, Doxygen configuration and API documentation.
- `tools/progress.py` plus `docs/progress.json` for weighted progress
  reporting by area.
- Forgejo Actions workflow that runs host checks and builds the Wii/Wii U
  artifacts in the pinned devkitPro image.
- Phase 2 virtual supervisor: MSR, SPRs, BATs, guest exception vectors,
  `rfi`, `sc`, DSI/ISI/program exceptions and the decrementer, with host tests.
- `vm_test` Wii U host: maps or allocates guest RAM, loads a DOL from SD and
  runs the interpreter on hardware.
- Phase 3A IPC mailbox at 0xCD000000 and the 0xCD800000 alias, with `/dev/es`,
  `/dev/fs` and `/dev/di` open/close handling, `IOS_Ioctlv` parsing and ES
  `GetTitleId`/`GetDeviceId`; host tests.
- Hardware verification: `vm_test` runs from mapped memory; DSI callbacks catch
  a bad load and resume.
- IPC hardware verification: `/dev/es` open and `ES_GetTitleId` succeed on a
  retail Wii U (`fd=1`, title id `00000001:00000002`).
- Async IPC completion, PPC IRQ flag/mask delivery through the guest external
  vector, and a fixed-capacity priority queue for IOS work.
- Hardware verification: the IRQ fixture opened `/dev/es`, caught the async
  completion IRQ and reported success (`mem80001008=1`).
- CPU bring-up fixes for unmodified libogc: low physical MEM aliases, segment
  registers, HID/GQR storage, basic FPU loads/stores, indexed access, extra
  arithmetic/logical opcodes and branch prediction handling.
- `cpu/tests/guest/libogc_probe`: unmodified-libogc app reaches `main`, opens
  `/dev/es`, reads the title ID and exits via `sc`; included in the pinned
  devkitPro regression job.
- High-word multiplies, timebase writes and the opcode-19 CR logical operations.
- `wii_dsp` DSPCSR/ARAM readiness model and PI IRQ registers at
  `0xCC003000`/`0xCC003004`.
- `vm_test` measures the interpreter: it times every `wii_cpu_run`, logs MIPS
  and guest frame rate over UDP every two seconds and appends a `perf` line
  (instructions, MIPS, guest fps, instructions per frame, interpreter busy
  share) to `sd:/vm_test.txt`.
- `tools/wiiprogs/gx_cpu_bench`: 600-frame CPU benchmark (integer CRC32,
  single/double float, memcpy and sort; about 527,000 instructions per frame)
  that draws a progress bar each frame and leaves a checksum at 0x80001004.
  First retail Wii U result: 3.98 MIPS, 7.45 guest fps, 98.75% of the time in
  the interpreter, checksum identical to the host.
- gxToGx2 graphics state beyond positions and colours, all host-tested:
  - Indexed vertex attributes. `gx_vertex_decode_indexed` resolves 8- and
    16-bit indices (including index-3 normals) through a guest-memory
    callback, and `wii_gpu` supplies guest RAM. Indexed draws now appear in
    frames instead of being dropped.
  - `gx/texture.h`: decoding of I4, I8, IA4, IA8, RGB565, RGB5A3, RGBA8, C4,
    C8, C14X2 (with a TLUT) and CMPR textures to linear RGBA8.
  - `gx/bp_state.h`: a BP shadow covering TEV stages, TEV and konst
    registers, texture maps, TLUT loads, blend, depth, alpha test and gen
    mode, with the BP write mask applied.
- `gx_libogc_textured`: a libogc fixture that draws from indexed position and
  colour arrays with an RGB5A3 texture and a CI8 texture with a TLUT.
- ADR 0004 (proposed): generate GLSL per TEV state and compile it on the
  console with CafeGLSL, with precompiled fallback shaders.
- NAND filesystem on a host directory (ADR 0005). vIOS now serves `/dev/fs`
  (CreateDir, CreateFile, ReadDir, GetAttr, SetAttr, Delete, Rename,
  GetStats, GetUsage, GetFileStats; Format is refused) and opens NAND file
  paths for `IOS_Read`, `IOS_Write` and `IOS_Seek`, with IOS FS error codes.
  Guest paths follow the IOS rules, and `..`, `.`, `\` and `:` are rejected
  so nothing outside the root is reachable. `cpu/src/nand.c` holds the model
  and `cpu/src/nand_host.c` the few POSIX calls.
- A generated default SYSCONF (`SCv0`, 22 items including `BT.DINF`,
  `BT.CDIF`, `IPL.LNG`, `IPL.AR`, `IPL.E60`, `IPL.PGS` and `IPL.SADR`) and
  an encrypted USA NTSC `setting.txt` (`cpu/src/sysconf.c`), installed into
  the NAND root when missing. libogc's `CONF_Init` now succeeds, and
  `WPAD_Init` returns 0 and reaches `WPAD_STATE_ENABLED`; it returned
  `WPAD_ERR_BADCONF` before.
- `run_guest`: `WII_NAND_ROOT` selects the NAND root. Unset, each run gets a
  temporary directory that is deleted at exit; `off` disables the NAND.
  `vm_test` keeps its NAND at `sd:/wiiu/vm/nand`.
- `cpu/tests/guest/isfs_probe`: a libogc fixture that runs ISFS (create,
  write, read back, stats, attributes, listing, usage, rename, delete, a
  traversal attempt) and reads CONF settings; the devkitPro job requires all
  of it to pass.
- Contributor documentation for the public repository: `CONTRIBUTING.md`
  (workflow, standards, legal rules, AI-assisted contributions),
  `CODE_OF_CONDUCT.md`, `SECURITY.md`, `docs/roadmap.md` (milestones M0–M6
  with exit criteria) and `docs/hardware-testing.md` (running `vm_test`,
  reference results, what to report).
- GitHub project setup: Actions CI (`.github/workflows/ci.yml`, the same jobs
  as Forgejo), issue forms (bug, hardware test report, feature or task), a
  pull request template, and `tools/github/project.json` with labels,
  milestones and 26 starter issues, applied by `tools/github/bootstrap.py`.
- gxToGx2 frames carry texture coordinates and per-draw state (issue #1).
  `gx_xf_texgen` generates each coordinate as XF does (source row, input
  form, 2x4/3x4 texture matrix, dual-tex post matrix), and every draw names
  a `gx_draw_state`: its TEV stages, the texture maps they sample, TEV and
  konst colours, swap tables, blend, depth, alpha test and cull. Packet
  version 3 serializes both; `gx2_replay` reads it and its `triangle.gxp`
  is regenerated. `run_guest` prints each draw's state, and CI builds
  `gx_libogc_textured` and checks its texture coordinates, TEV stage,
  texture maps (against the `.elf`'s symbols), blend and depth state.
- TLUT loads copy their palette from guest memory into a 512 KiB TMEM shadow
  in `wii_gpu`, and `gx_frame_builder_decode_texture` decodes a texture map,
  colour-indexed formats through that palette (issue #6). `run_guest`
  prints each map's first texels, and CI checks `gx_libogc_textured`'s CI8
  texture against its palette.
- ADR 0007: the guest runs on core 2, and GX2, presentation and the shader
  cache stay on the main core 1, with shader compiles on a lower-priority
  thread there. It supersedes ADR 0002's core assignment, based on the
  threading prototype's hardware measurements.
- A build image with CafeGLSL, the GLSL-to-GX2 shader compiler (ADR 0004):
  `tools/container/Dockerfile` adds its Wii U static library release
  (1.0.0-rc1, checked by SHA-256) to the pinned devkitPPC image, and the
  `devkitPPC image` workflow publishes it to the GitHub Container Registry
  as `ghcr.io/tucuxi-emu/devkitppc-cafeglsl`. A minimal program linking it
  grows by about 12.6 MB of code and data.
- The shader compile thread (step 3 of the threading and shader cache plan):
  `vm_shader_compiler` runs CafeGLSL on the main core below the main
  thread's priority (ADR 0007); the main thread pumps it once per refresh,
  handing over requests from the `gx_shader_cache` table and recording the
  results. Every shader is compiled in uniform block mode.
- `vm_test` benchmarks the shader compile thread (issue #3): 14 preset
  shaders (GLSL 3.30 and 4.50 probes, and TEV-like 1-, 2-, 4- and 8-stage
  chains) compile in the background while the guest runs, and
  `sd:/vm_shaders.txt` records init and compile times, heap use and any
  compiler log. CafeGLSL makes `vm_test` 4.3 MB text and 8.4 MB data.
- ADR 0004 accepted: TEV pixel pipelines become GLSL generated per shader
  ID, compiled on the console with CafeGLSL and cached, with precompiled
  fallbacks. The hardware measurements (issue #3) are in the ADR.
- The TEV shader generator (issue #4): `gx_tev_pixel_glsl` writes the GLSL
  4.50 pixel shader for a shader ID in integer arithmetic following
  Dolphin (all 16 stages, compare modes, swaps, konst, destinations, alpha
  test), with the uniform block layout the renderer fills
  (`gx_tev_uniforms`) and a matching vertex shader. Host tests cover every
  `GX_SetTevOp` preset, with golden files; `vm_test`'s benchmark now
  compiles generated shaders on the console.
- Drawing with TEV shaders (issue #2): the renderer draws each draw with
  its generated shader, uniform block, textures (decoded on the guest
  thread at the frame handoff, `gx_frame_textures_build`), samplers, depth
  test and blending, falling back to the fixed shader until a shader is
  compiled. `gx_libogc_textured` draws correctly on a retail Wii U, with no
  late refresh. Compiled shaders are flushed for the GPU before use; without
  that the first draw hung the GPU for a second.
- The shader store on the SD card (`sd:/wiiu/vm/shader_store.bin`): the
  compile thread loads stored shaders at boot and appends new ones
  (`vm/shader_blob.h` flattens a `GX2PixelShader`), replacing the file when
  the generator, blob or compiler version changes and cutting off a
  damaged tail. On a Wii U, 58 shaders load in 55-59 ms (about 550 ms
  cold) instead of compiling for 3.5 s. The compile thread makes no GX2
  call; two such calls had frozen the app.
- REL modules (issue #24): `tools/relbuild.py` packs a linked PowerPC module
  ELF (built freestanding at address 0 with `--emit-relocs`) into the REL
  section table, name, delta-coded relocation lists and imp table, and
  `tools/wiiprogs/rel_probe` links the packed module guest-side with
  ADDR32, ADDR16_LO/HI/HA, ADDR24, REL24, ADDR14 and REL14 relocations, then
  calls its `_prolog`. The module keeps its link-time layout in the file, so
  PC-relative branches need no relocation. CI builds the module and requires
  the probe's link status, `_prolog` result and relocation count. Imports,
  exports by name and `OSLinkFixed` are not covered yet.
- `launcher`: a Wii U front end that lists the DOL files in `sd:/wiiu/vm` and
  runs the one chosen with the GamePad, on the same `tucuxi_vm` and
  `tucuxi_vm_gx` libraries as `vm_test`. It returns to the menu when a program
  stops, appends one line per run to `sd:/launcher.txt`, and frees the OSScreen
  menu before `WHBGfxInit()`. It starts the TEV compile thread and shares the
  shader store with `vm_test`, so programs draw with their TEV shaders once
  compiled. First version: one folder, DOL only (issue #26, ADR 0009).
- ADR 0009 (proposed): a same-ISA block recompiler for guest code, covering
  block discovery, the code cache, staged register mapping, memory helpers,
  self-modifying code and a per-block differential test plan against the
  interpreter.
- Recompiler front end: `cpu/src/recomp.c` discovers integer basic blocks and
  classifies every instruction as integer, compare, memory, branch, system or
  floating point, with 16 host tests. Untranslatable instructions end the
  block and stay with the interpreter.
- `tools/wiiuprogs/codegen_probe`: a hardware probe that reports the Wii U
  codegen area, its core and whether generated PowerPC code can be copied and
  executed (ADR 0009's open question). On a retail Wii U (2026-12-14) it
  found a 32 MiB area at `0x01800000` on core 1; the RW/copy/RX path executed
  generated code correctly (42 from an add-one function), while
  `OSCodegenCopy` itself returned false. M2's codegen prerequisite is met.
- Recompiler emitter (ADR 0009 stage c): `wii_recomp_emit_block` turns
  non-record integer ALU blocks plus `b`, `bl` and `blr` into a callable
  PowerPC function over the `wii_cpu` context. Host tests execute the
  emitted words through the interpreter and compare the guest state.
- `vm_codegen`: a wrapper for the Wii U codegen area that allocates aligned
  code, flushes it and switches it to executable through the hardware-proven
  RW/RX path.
- `tools/wiiuprogs/recomp_probe`: emits one integer block, runs it from the
  codegen area and compares all GPRs and the guest PC with the interpreter.
  On a retail Wii U (2026-12-14) the emitted block matched all 32 GPRs, the
  expected values and the guest PC (status 0).
- Recompiler compares and conditional branches: `cmp`, `cmpl`, `cmpi` and
  `cmpli` update the guest CR from the host comparison (with the guest XER's
  SO bit), `mfcr`/`mtcrf` move CR fields, and `bc`, `bdnz` and `bdz` evaluate
  CR or CTR conditions and leave by the taken or fallthrough path. Five new
  host tests execute the emitted code through the interpreter; `recomp_probe`
  now also checks a taken/not-taken conditional block on hardware.
- Recompiler memory accesses: `lwz`, `lwzu`, `lbz`, `lbzu`, `lhz`, `lhzu`,
  `lha`, `lhau`, `stw`, `stwu`, `stb`, `stbu`, `sth` and `sthu`, plus the
  indexed `lwzx`, `lbzx`, `lhzx`, `lhax`, `stwx`, `stwux`, `stbx` and `sthx`,
  call `wii_recomp_load`/`wii_recomp_store`. Those use the new
  `wii_cpu_read_memory`/`wii_cpu_write_memory`, so a fault raises a precise
  guest DSI (or halts in harness mode) and the block exits before applying an
  update form. `recomp_probe` gains a memory block that checks loads, stores,
  byte/halfword forms and guest memory against the interpreter.
- Recompiler block cache and dispatcher: `vm_recomp` compiles a guest block on
  first use, caches it by guest PC and calls it; `vm_codegen` can reopen the
  area between blocks. `recomp_probe` gains a loop block that sums 1..10 over
  three blocks and compares the result and memory with the interpreter.
- Recompiler throughput probe: block E runs a 1,000,000-iteration integer loop
  through `vm_recomp` and reports interpreted and recompiled MIPS from the
  same guest program on hardware.
- `vm_test` can run its guest through the recompiler when built with
  `TUCUXI_RECOMPILER=1`. `vm_machine_run` dispatches blocks, falls back to one
  interpreter instruction for unsupported blocks, ticks devices at block
  boundaries and accounts the decrementer by block. `vm_recomp` uses a
  4096-entry hash cache so real guest code does not thrash a 64-block table.
  A `gx_cpu_bench` hardware run is pending.
- `vm_test` starts the guest thread on `OSGetCodegenCore()` when the
  recompiler is enabled. The first boot froze because the guest ran on core 2
  while codegen is restricted to core 1; the interpreter layout still uses
  core 2.
- Recompiler: blocks keep floating-point, paired-single and every other
  instruction without a native form. The interpreter's decode and execute
  half is now `wii_cpu_execute`, and generated code calls it through
  `wii_recomp_execute` for those instructions, so they keep the interpreter's
  exact semantics without ending the block. System instructions that can
  change control flow, translation or timing still end a block
  (`wii_recomp_ends_block`). Record forms, `andi.`/`andis.` and
  `mfspr`/`mtspr` for XER, LR and CTR are now native. `vm_recomp` remembers
  addresses where no block can start, emits the prefix of a block that fails
  part-way, and keeps its emission buffer off the guest stack; `vm_test`'s
  code area grows from 4 to 16 MiB. A new host test bridge
  (`cpu/tests/test_recomp_exec.c`) runs emitted blocks that call helpers and
  compares them with the plain interpreter.
- Recompiler coverage counters. `vm_recomp` counts instructions run natively,
  by the interpreter helper and by dispatcher steps (with the reason), and the
  operations most often run outside native code (`wii_recomp_op_key`,
  `wii_recomp_name`); `vm_test` writes them to `sd:/vm_test.txt` as `recomp`,
  `recomp_helper` and `recomp_interp` lines. `WII_RECOMP_STATS=1 run_guest`
  estimates the same split on the host: `gx_cpu_bench` is 85.0% native and
  15.0% helper, almost all floating point.
- Recompiler: `subfic` and the scalar floating-point loads and stores
  (`lfs`, `lfd`, `stfs`, `stfd`, with update and indexed forms) are native.
  The access goes through `wii_recomp_fp`, which calls the interpreter's own
  conversion code (`wii_cpu_fp_memory`), so results match the interpreter
  bit for bit. The host estimate for `gx_cpu_bench` rises from 85.0% to
  92.9% native.
- `WII_RECOMP_SIM=1 run_guest` runs a whole guest through the recompiler's
  emitted blocks on the host: a second interpreter executes the generated
  PowerPC code, and stub addresses bridge to the real helpers. The dispatcher
  mirrors `vm_recomp_step`. `gx_cpu_bench` runs all 600 frames this way with
  checksum `0xB5FEFF78`.
- Recompiler block chaining. A block's direct exits jump straight to the
  next compiled block while `cpu->recomp_budget` lasts; the dispatcher sets
  the budget (at most 2048 instructions, never past the decrementer) and
  links chain slots as blocks are compiled (`wii_recomp_link_word`). Blocks
  count their own runs, so the dispatcher no longer updates statistics per
  block; the `recomp` line adds `dispatches`, `chain` (blocks per dispatch)
  and `links`. On the host simulator `gx_cpu_bench` needs 176,504
  dispatches instead of 43.6 million.
- Video interface (`cpu/src/vi.c`, `wii_vi`): VI registers at 0xCC002000,
  display interrupts DI0-DI3 raised when the beam (timed from the timebase
  and the guest's vertical timing, NTSC fallback) reaches their line, the
  picture the VI scans out (`wii_vi_picture_get`), integer YUY2 to RGBA
  conversion, whole-number scaling with an aspect-preserving shrink as the
  fallback (`wii_vi_fit`, `wii_vi_blit`), and the Hollywood GPIO block that
  libogc uses to reach the video encoder. libogc's `VIDEO_Init` used to take
  a DSI on that block; all eleven devkitPro examples tried now reach their
  main loop and wake on every retrace. `WII_XFB_DUMP=<file.ppm> run_guest`
  writes the framebuffer at the halt.
- Wii U XFB presentation: when a program draws no GX frames, `vm_display`
  converts the VI's picture once per retrace on the guest thread (never
  waiting for the presenter), and the presenting thread blits it at the
  largest whole-number scale into a linear surface per screen and copies it
  to the colour buffer with `GX2CopySurface`, without shaders. Screens whose
  buffer is not single-sampled RGBA8 keep the clear colour. The display
  summary adds a `vi` line with the XFB counters.
- `tools/wiiprogs/console_demo`: a libogc console program written for this
  project that prints through the framebuffer console and updates a frame
  counter, clock and bouncing marker every retrace; the release's sample
  `test.dol`. `THIRD_PARTY.md` carries the notices for what it links
  (libogc, newlib, libgcc).

### Changed

- Textures are decoded and uploaded once per image, not once per frame. A
  `gx_texture_cache` (`gx/texture_cache.h`) lists the images the renderer
  holds, keyed by `gx_texture_image_of()` (address, size, format, palette, not
  the sampler); the guest side decodes only new images
  (`gx_frame_textures_build_cached()`) and the renderer uploads only those,
  keeping the rest in its arena across frames. A TLUT load makes the images
  that read it stale, and `vm_display_invalidate_texture()` covers texels
  rewritten in place. `vm_shaders.txt`'s `draw` line counts hits, uploads,
  reuses and evictions.
- Textures have mip pyramids: levels are generated once on upload with a 2x2
  box filter (`gx_texture_mip_down()`), to the count the sampler's LOD range
  can ask for (`gx_texture_image_lods()`), and the sampler clamps its LODs to
  them.
- Culling follows a draw's GEN_MODE cull mode through `gx_cull_rules_for()`,
  which inverts GX's naming (GX names the face it culls) into GX2's. It stays
  off until the front-face test, `tools/wiiprogs/gx_cull`, has run on a
  console (`GX_CULL_VERIFIED` in `gx/cull.h`).
- `gx_cull`: a fixture that draws one quad per cull mode over a magenta and
  cyan 2x2 texture, to record which winding GX treats as front. Documented in
  `docs/hardware-testing.md`.

- Container build scripts detect an engine (Apple `container`, `podman`,
  `docker`) instead of assuming Apple's `container` CLI; `CONTAINER_ENGINE`
  still overrides.
- `scripts/ppc_container.sh` now uses Apple's `container` CLI with a pinned
  image.
- Refreshed the README and phase/API documentation to distinguish the working
  host VM and hardware harnesses from the unfinished launcher, IOS and GX work.
- The host test runner holds 256 tests instead of 128, and a test dropped
  because the registry is full now fails the run instead of vanishing. The
  suite had reached exactly 128.
- gxToGx2 is part of this repository instead of a submodule (its history is
  kept under `gxToGx2/`), so CI now builds and tests it along with the
  graphics `vm_test`. The empty `vIOS` submodule is gone; IOS services live
  in `cpu/src/ios.c`.
- Licensed under GPL-2.0-or-later (`LICENSE`), compatible with Dolphin. Source
  files carry `SPDX-License-Identifier` headers.
- The project is now called Tucuxi (a river dolphin, after Dolphin) instead
  of WiiToWiiU, which used Nintendo trademarks in its name. The README is
  rewritten for a public audience, and `AGENTS.md` no longer assumes the
  maintainer's machine or server.
- The README's AI disclosure now says concretely who does what: the design
  is the maintainer's (recorded in the ADRs), most code is written by AI
  agents (local and cloud models) under that direction, and every change is reviewed, tested and
  checked on hardware. It also explains why AI is used at all.
- New top-level `lib/` for shared Wii U host code, so `tools/` goes back to
  holding scripts and small test programs (ADR 0006). Its first piece is the
  `tucuxi_vm` library with `vm_memory` (`lib/include/vm/memory.h`), the guest
  MEM1/MEM2 mapping that was inline in `vm_test`'s `main.c`; `vm_test` now
  links it. Behaviour is unchanged.
  The padscore Wii Remote backend moved there too (`vm/wpad.h`, `vm_wpad_*`,
  formerly `vm_test`'s `wpad_wiiu.c`), the throughput counters
  (`vm/perf.h`) and the machine setup (`vm/machine.h`: guest RAM, vIOS and
  its devices, the SD-card NAND, DOL loading, the CPU and its tick), so
  `vm_test`'s `main.c` keeps only what is specific to the harness.
- `vm_test`'s frame loop moved to `lib/` as `vm_display` (`vm/display.h`) in
  a new optional `tucuxi_vm_gx` library, built when gxToGx2 is present: the
  `wii_gpu` device, the gxToGx2 renderer, one guest frame per display
  refresh and drawing on the TV and GamePad. `vm_test` links it instead of
  compiling the GX sources itself. Behaviour is unchanged.
- `lib/` builds the portable VM for the Wii U as `tucuxi_wii`, which
  `tucuxi_vm` links, so Wii U programs no longer list `cpu/src` files;
  `vm_test`'s CMake is down to its own `main.c`. It also picks up
  `pqueue.c`, which the host build already had.
- `vm_test` runs the guest on its own thread on core 2 (`vm_runner`,
  `vm/runner.h`), and the main thread keeps ProcUI and GX2 and presents.
  Completed frames reach it through two handoff slots and
  `OSMessageQueue`s (`vm_display_publish`, `gx_frame_copy`), which also pace
  the guest to at most one frame per refresh. This prototypes ADR 0002 with
  the cores swapped. The result file's `refreshes` now counts refreshes
  drawn, and an early exit still writes it.
- The build image is pinned in one place, `tools/container/env.sh`, which
  every build script sources (it also picks the container engine); a test
  checks that the CI workflows and docs repeat the same digest.
- Builds and CI use the published build image with CafeGLSL,
  `ghcr.io/tucuxi-emu/devkitppc-cafeglsl` (pinned by digest in
  `tools/container/env.sh`), instead of the plain devkitPPC image it is
  built from.

### Fixed

- Recompiler: CR logical instructions (`crxor`, `cror`, `mcrf`, ...) in the
  middle of a block were emitted as nothing, because every opcode-19 word was
  treated as the block's final branch. `crclr 6` comes before every variadic
  call, so CR bit 6 kept a stale value.
- Recompiler: native `srawi` set the host's XER[CA], not the guest's.
- Interpreter: FPRF result classes were written into FPSCR without their
  field shift, so a result such as infinity overwrote exception-enable bits
  (dividing by zero also set `ZE`).
- `vm_test` did not link after the Bluetooth device landed (`bt.c` was missing
  from its sources). It also now attaches the Bluetooth controller.
- `gx_libogc_triangle` drew without loading a projection, relying on whatever
  the projection registers held. It now loads an orthographic projection with
  `GX_LoadProjectionMtx`, so it is correct on hardware.
- `run_guest`: the pixel engine finish interrupt was raised on PI cause bit
  30 instead of bit 10, so libogc never ran its handler and `GX_DrawDone`
  slept forever. The PE interrupt status write (`0xCC00100A`) now
  acknowledges finish and token, so the interrupt no longer fires
  continuously.
- Interpreter: XO-form arithmetic (`add.`, `subf.`, `neg.`, `mullw.`, `divw.`
  and the carrying forms) ignored the record bit and left CR0 stale. libogc's
  `USB_OpenDevice` used `subf.` and built the device path `57e305`.
- vIOS: deferred requests are acked on receipt. Replies are queued instead of
  overwriting each other. A reply now writes `IPC_CMD_REPLY` at +0 and moves
  the original command to +8 like hardware IOS, so libogc translates the
  buffer pointers back before freeing them. Previously every IOCTLV leaked its
  vectors from the IPC heap. libbte stopped after 25 HCI commands because of
  this.
- Interpreter: primary opcodes 56/57/58/60 were decoded as string moves, but
  on Broadway they are paired-single quantized loads/stores. libogc's
  `WriteMtxPS4x3` (`psq_l f12, 8(r25)`) therefore overwrote r12/r13, the
  small-data anchor; `GX_Init` then took a DSI, panicked, and spun in the
  reset-callback loop that looked like GX state being re-sent. The string
  moves now decode as opcode 31 extended forms (`lswx` 533, `lswi` 597,
  `stswx` 661, `stswi` 725), with the 5-bit NB field and the XER byte count
  for the indexed forms.
- Interpreter: `fmul`/`fmuls` multiplied frA by frB instead of frC, which
  squared libogc's `GX_SetFog` mantissa instead of halving it and hung
  `GX_Init`.
- The GX pipe capture hook dropped 8- and 16-bit writes, which libogc uses for
  every command's opcode and register bytes; it now records the pipe as a byte
  stream, so libogc's `GX_Init` command stream decodes.
- Interpreter: `stfiwx` had the wrong opcode number and never ran; added
  `lswi`/`stswi`/`lswx`/`stswx`, `addze`/`addme`/`subfze`/`subfme`, `extsb`,
  `extsh` and `stwux`, all exercised by libogc on the GX path.
- CPU record-form CR0 results, wide/arithmetic shifts and carry reporting,
  linked `bclr` targets, floating-point load/store displacements, `dcbz` cache
  block zeroing and `stwcx.` reservation-address checks.
- Signed multiply/divide overflow no longer invokes host C undefined behavior.
- `run_guest` validates numeric arguments, honors a step limit when a dump
  address is also supplied, reports abnormal guest exits and cleans up setup
  failures.
- Bulk-memory host-pointer validation, MMIO mapping queries and boot-info write
  failure handling.
- Guest exception vectors now use the standard 0x80000000 base; the
  decrementer continues running while EE is disabled and retains a pending
  exception until delivery.
- IOS IPC rejects unaligned registers, unterminated paths and overflowing
  ioctlv vector offsets; completion addresses stay bound to their request and
  output vectors are validated before writing.
- IOS models the second mailbox-acknowledge phase through the ACR register and
  uses RI to keep completion timing aligned with libogc's nested `rfi` stubs.
- Guest exceptions clear RI as well as EE, allowing libogc's IRQ-safe scheduler
  path to run; OPEN replies return the new descriptor in `result`.
- `mtfsf` applies only the selected FPSCR fields and `mffs` transfers raw
  status bits rather than performing a floating-point conversion.
- DOL and ELF loaders validate all sections/segments before modifying guest
  RAM, so a malformed later section cannot leave a partial image.
- `vm_test` releases partial Wii U mappings and fallback allocations on every
  initialization and shutdown path.
- Progress-manifest type validation and finite, bounded `--fail-under` values.
- Interpreter: `eqv` and `orc` (opcode 31, XO 284 and 412) were missing.
  gcc emits `eqv` in table-driven CRC32 loops; `gx_cpu_bench` stopped on it.
- Interpreter: the floating-point update and indexed loads/stores (`lfsu`,
  `lfdu`, `stfsu`, `stfdu`, `lfsx`, `lfsux`, `lfdx`, `lfdux`, `stfsx`,
  `stfsux`, `stfdx`, `stfdux`) were missing; only the plain D-forms and
  `stfiwx` existed. All twelve now share one access helper.
- The host build failed on macOS 27: its SDK only declares `mkdtemp` when
  `__DARWIN_C_LEVEL` is full, so `run_guest.c` and the NAND tests, which ask for
  strict POSIX 2008, no longer saw it. They now also define `_DARWIN_C_SOURCE`.
- `vm_test` lost about 1% interpreter throughput when it moved onto `lib/`:
  the GPU was serviced through a function pointer and a wrapper, two extra
  calls before every guest instruction. `vm_display` now installs its own
  CPU tick that calls the GPU directly, and the machine's tick steps are
  inline helpers (`vm_machine_tick_input`, `vm_machine_tick_ios`).
- `recomp_probe` froze while running block D: its two `vm_recomp`
  dispatchers were locals in `main`, and at about 90 KB each since the
  coverage counters and emission buffer were added, they overflowed the
  main thread's stack. They are static now.
- `dcbst` raised a program exception. libogc's `DCStoreRange` uses it, so
  `VIDEO_Init` (and with it every console program) stopped there once the
  video encoder accesses worked.
- `mcrf` raised a program exception; newlib's `vfprintf` uses it for some
  formats, so `console_demo` stopped in its first `printf` of a number.
- `WII_RECOMP_SIM=1 run_guest` counted its step limit in dispatches, each
  up to 2048 instructions, so a limited run of a program that never exits
  ran far longer than asked. It now counts instructions.
