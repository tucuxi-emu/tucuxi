# Homebrew compatibility list

The programs Tucuxi 0.4.0 was measured against (see the
[roadmap](roadmap.md#release-plan)). The list stays in use: 0.5.0 needs a correct
picture in three of them ([graphics list](graphics.md)).

**0.4.0 was ready when at least 15 of these 20 were Usable or better on a
retail Wii U**, with none of them crashing the console. It was released on
2026-12-22 with 16.

## Ratings

| Rating | Meaning |
|---|---|
| Works | Does what it does on a Wii, with at most small faults |
| Usable | Its main purpose works; slow, or with visible or audible faults |
| Starts | Reaches its own screen, but cannot be used |
| Fails | Stops, crashes or shows nothing |
| - | Not rated yet |

A rating is for one version of the program, from a run on a Wii U with the
Tucuxi version given. Host VM results help to find faults but do not count.

## The list

All but one are in the [Open Shop Channel](https://oscwii.org/) catalogue;
versions are those of 2026-12-21. The exception is WiiDoom, whose fork is
released on GitHub. "Tests" is what each is expected to exercise, from its
description and controls.

| Program | Version | Tests | Source | Wii U rating |
|---|---|---|---|---|
| **Text and system** | | | | |
| LibreShop | 0.2 | Console text, network, SD card writes | [GPL-3.0](https://github.com/OpenShopChannel/libreshop-client) | Works (0.4.0-dev): downloads and installs apps |
| BetterPii | 1.0.0 | Long integer computation, memory | [no licence given](https://github.com/dakotath/betterpii) | Works (0.4.0-dev): ran for 31 minutes, 2,168 digits checked and correct; 7% of full speed |
| WiiFractals | 1.0 | Floating point | [GPL-3.0](https://github.com/abdelali221/WiiFractals) | Usable (0.4.0-dev): draws correctly, at 23% of full speed |
| Text-based Controller Test | 1.3 | Every button; Nunchuk and Classic Controller | [Apache-2.0](https://github.com/sctech-tr/tbct-wii) | Works (0.4.0-dev) |
| **2D graphics** | | | | |
| BounceWii | 1.0.0 | Simple textured drawing | [GPL-3.0](https://github.com/Greeg0/BounceWii) | Works (0.4.0-dev) |
| Wii-Tac-Toe | 1.1.0 | GRRLIB menus and text | not found | Usable (0.4.0-dev): correct picture, slow with much text |
| Wii Static | 1.0.0 | Very many small draws | not found | Usable (0.4.0-dev): correct picture, at 34% of full speed (21 frames per second) with large grains; 7% with fine ones (0.5.0) |
| Flapwii Bird | 1.2.1 | Timers, sprites | [GPL-3.0](https://github.com/TheBlueOompaLoompa/flapwii-bird) | Usable (0.4.0-dev): plays well |
| SnakeWii | 1.8.5 | A small complete game, settings | [MIT](https://github.com/abdelali221/SnakeWii) | Usable (0.4.0-dev): plays and saves; 70% of full speed on average, and it dropped some sound |
| Tetwiis | 1.1 | A larger game with music | [no licence given](https://github.com/dpembo/tetwiis) | Usable (0.5.0-dev): plays with music, at 55% of full speed on average; slows down as the field fills |
| GRRLIB Examples Collection | 0.1.2 | 19 small 2D and 3D cases of a common library | [GRRLIB, MIT](https://github.com/GRRLIB/GRRLIB) | Usable (0.5.0-dev): at 37-77% of full speed, depending on the example |
| 240p Test Suite | 1.20 | Video modes, scaling, patterns with known results | [public](https://github.com/ArtemioUrbina/240pTestSuite) | Usable (0.4.0-dev): correct picture, at 71% of full speed; some parts are slow |
| **Sound and complete 2D games** | | | | |
| ASCII Odyssey | 1.1.0 | Generated music, text graphics | [GPL-3.0](https://github.com/cmyksoda/ASCII-Odyssey) | Usable (0.5.0-dev): plays with music, at 63% of full speed |
| Terri-Fried | 1.0 | Pointer or buttons, sound effects | [no licence given](https://github.com/PolyMarsDev/Terri-Fried) | Usable (0.5.0-dev): plays with sound, at 70% of full speed (42 frames per second) |
| OpenHCL | 2023.09.08 | A full game with data files and saves | [GPL-3.0](https://github.com/JeffRuLz/OpenHCL) | Usable (0.4.0-dev): plays very well with sound, at 93% of full speed |
| SuperTux Wii | 0.1.4-wii-d.08 | A larger port, many data files, music | [GPL-3.0](https://github.com/DeltaResero/SuperTux-Wii) | Usable (0.5.0-dev): two levels played, correct picture, 92% of full speed on average; loads for 10 to 20 seconds |
| **3D** | | | | |
| ClassiCube | 1.3.9 | 3D worlds, pointer, network | [public](https://github.com/ClassiCube/ClassiCube) | Starts (0.4.0-dev): correct picture, but in a world it runs at 2-16% of full speed, too slow to play |
| WiiDoom (fork) | 0.5 | Doom's software-drawn 3D, Nunchuk or Classic Controller, saves; needs your own Doom data | [PrBoom, GPL-2.0](https://github.com/smitnich/WiiDoom-Fork) | Usable (0.4.0-dev): plays with a real Wii Remote and Nunchuk, at 27% of full speed on average |
| Neverball | 1.6.0+git20180603 | 3D, tilt control, 120 MB of data | [public](https://github.com/Neverball/neverball) | Starts (0.5.0-dev): correct picture, but at 9-11% of full speed, too slow to play |
| **Emulators** | | | | |
| FCE Ultra GX | 4.0.6 | A libwiigui menu with pointer, steady sound and speed | [public](https://github.com/dborth/fceugx) | - |

Seventeen of the 20 meet the bar, SuperTux Wii since 0.5.0, and none of those
crashed the console. FCE Ultra GX has not been tried on a Wii U. Neverball's
floor reflections have not been looked at; B on its title screen is Exit.
Speeds are averages over one session.

Test FCE Ultra GX only with freely distributed homebrew, such as the 240p
Test Suite's NES version. Do not use commercial ROMs, and do not commit any
of these programs or their data to the repository.

Test WiiDoom with the `DOOM.WAD` of a copy of Doom you own. That file is
copyrighted: never commit it, share it or put it in a release package.

WiiDoom has no demos, so it stays on its title picture until HOME opens the
menu. With a real Wii Remote, hold the GamePad's TV button for that: the
remote's own HOME opens the Wii U's menu.

## Host survey, 2026-12-21

This survey predates WiiDoom, which has since replaced CavEX on the list.

Every program ran in `run_guest` for up to 1 billion instructions with a
Wii Remote connected and, apart from two, no buttons pressed. The host
decodes GX commands but does not draw them, so for GX programs this shows
that they run and send drawing commands, **not that the picture is right**.

15 of the 20 ran without a fault as far as they were taken:

| Result | Programs |
|---|---|
| Screen checked and correct | LibreShop 0.2, BetterPii, WiiFractals (draws a fractal), Text-based Controller Test (shows A, B and Up), ClassiCube (offers to download its resources) |
| Runs and draws every frame; picture not checked | BounceWii, Wii-Tac-Toe, Wii Static, Flapwii Bird, Tetwiis, GRRLIB Examples, ASCII Odyssey, Terri-Fried, OpenHCL, CavEX |

Five stop:

| Program | What happens | Cause |
|---|---|---|
| Neverball | The GX command stream goes out of step | The `0x48` fault below |
| SuperTux Wii | The GX command stream stalls; with that fixed it draws a few frames, then exits by itself | The `0x48` fault, then `tw`, which stopped a program whatever its condition. Fixed since: it reaches its title screen |
| SnakeWii | Exits: it cannot create a file on the SD card | Its libogc brings up the card but never reads a sector. The commands match LibreShop's in a different order. Fixed since: the library checks its buffers against the end of MEM1 at `0x80003108`, which was 0 |
| 240p Test Suite | Waits for ever before setting up video, with or without a Wii Remote | The same word in low memory. Fixed since |
| FCE Ultra GX | Its exception handler ends the program before video is set up | Unknown |

Faults that affect several programs:

- **GX command `0x48` is decoded with the wrong length.** It is one byte
  (libogc's `GX_InvVtxCache()` writes only that), but the decoder skips four
  more and so loses part of the next command. `gxToGx2/tests/test_fifo.c`
  repeats the mistake. Every GX program that ran sent it at least once,
  OpenHCL every frame. Fixed after the survey: the unknown commands fell to
  zero in all of the programs rerun, and Neverball keeps drawing (67 frames
  in 1 billion instructions, against 2).
- **Homebrew sound was not emulated.** Seven programs load a DSP program of
  their own, libogc's ASND or AESND, and Tucuxi only knew Nintendo's AX. This
  could hang a program: Tetwiis's Play stops the menu music with libogc's
  `MP3Player_Stop()`, which waits for a thread that waited for room in a full
  sound buffer. Fixed after the survey: Tetwiis starts and plays on a Wii
  U, and the music recorded on the host matches its MP3 file.
- **LibreShop 0.3** (not on the list) opens `/dev/net/ip/top` a second time
  and is refused, which probably explains "Network configuration failed".

## Choosing programs

- Its source is public where possible, so a fault can be traced. The two
  exceptions were already tried on the Wii U.
- Each covers something the others do not.
- No programs that change a console's system software (IOS or channel
  installers), and none that need a commercial game. WiiDoom is the one
  exception: its engine is free software, and Doom's data is easy to buy.

Replace a program only with a reason in the commit message, and keep the
number at 20 so results stay comparable.
