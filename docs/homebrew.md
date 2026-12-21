# Homebrew compatibility list

The programs Tucuxi 0.4.0 is measured against (see the
[roadmap](roadmap.md#release-plan)). **Draft:** the choice is not final until
the first survey has run.

**0.4.0 is ready when at least 15 of these 20 are Usable or better on a
retail Wii U**, with none of them crashing the console.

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

All are in the [Open Shop Channel](https://oscwii.org/) catalogue; versions
are those of 2026-12-21. "Tests" is what each is expected to exercise, from
its description and controls. The survey will confirm it.

| Program | Version | Tests | Source | Wii U rating |
|---|---|---|---|---|
| **Text and system** | | | | |
| LibreShop | 0.2 | Console text, network, SD card writes | [GPL-3.0](https://github.com/OpenShopChannel/libreshop-client) | Works (0.3.0) |
| BetterPii | 1.0.0 | Long integer computation, memory | [no licence given](https://github.com/dakotath/betterpii) | Works (0.2.1) |
| WiiFractals | 1.0 | Floating point | [GPL-3.0](https://github.com/abdelali221/WiiFractals) | - |
| Text-based Controller Test | 1.3 | Every button; Nunchuk and Classic Controller | [Apache-2.0](https://github.com/sctech-tr/tbct-wii) | - |
| **2D graphics** | | | | |
| BounceWii | 1.0.0 | Simple textured drawing | [GPL-3.0](https://github.com/Greeg0/BounceWii) | Works (0.3.0) |
| Wii-Tac-Toe | 1.1.0 | GRRLIB menus and text | not found | Starts (0.3.0): graphics break up |
| Wii Static | 1.0.0 | Very many small draws | not found | Starts (0.3.0): a frame every two seconds |
| Flapwii Bird | 1.2.1 | Timers, sprites | [GPL-3.0](https://github.com/TheBlueOompaLoompa/flapwii-bird) | Fails (0.2.1): too slow to reach its first frame |
| SnakeWii | 1.8.5 | A small complete game, settings | [MIT](https://github.com/abdelali221/SnakeWii) | - |
| Tetwiis | 1.1 | A larger game with music | [no licence given](https://github.com/dpembo/tetwiis) | - |
| GRRLIB Examples Collection | 0.1.2 | 19 small 2D and 3D cases of a common library | [GRRLIB, MIT](https://github.com/GRRLIB/GRRLIB) | - |
| 240p Test Suite | 1.20 | Video modes, scaling, patterns with known results | [public](https://github.com/ArtemioUrbina/240pTestSuite) | - |
| **Sound and complete 2D games** | | | | |
| ASCII Odyssey | 1.1.0 | Generated music, text graphics | [GPL-3.0](https://github.com/cmyksoda/ASCII-Odyssey) | - |
| Terri-Fried | 1.0 | Pointer or buttons, sound effects | [no licence given](https://github.com/PolyMarsDev/Terri-Fried) | - |
| OpenHCL | 2023.09.08 | A full game with data files and saves | [GPL-3.0](https://github.com/JeffRuLz/OpenHCL) | - |
| SuperTux Wii | 0.1.4-wii-d.08 | A larger port, many data files, music | [GPL-3.0](https://github.com/DeltaResero/SuperTux-Wii) | - |
| **3D** | | | | |
| ClassiCube | 1.3.9 | 3D worlds, pointer, network | [public](https://github.com/ClassiCube/ClassiCube) | - |
| CavEX | Alpha 0.3.0 | 3D worlds, saves, Nunchuk | [GPL-3.0](https://github.com/xtreme8000/CavEX) | - |
| Neverball | 1.6.0+git20180603 | 3D, tilt control, 120 MB of data | [public](https://github.com/Neverball/neverball) | - |
| **Emulators** | | | | |
| FCE Ultra GX | 4.0.6 | A libwiigui menu with pointer, steady sound and speed | [public](https://github.com/dborth/fceugx) | - |

Three of the 20 meet the bar today. The 3D programs and the emulator are the
most likely to stay too slow before 0.5.0; five misses are allowed for that.

Test FCE Ultra GX only with freely distributed homebrew, such as the 240p
Test Suite's NES version. Do not use commercial ROMs, and do not commit any
of these programs or their data to the repository.

## Choosing programs

- Its source is public where possible, so a fault can be traced. The two
  exceptions were already tried on the Wii U.
- Each covers something the others do not.
- No programs that change a console's system software (IOS or channel
  installers), and none that need a commercial game.

Replace a program only with a reason in the commit message, and keep the
number at 20 so results stay comparable.
