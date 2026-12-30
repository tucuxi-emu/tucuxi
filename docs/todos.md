# TODO and project status

Updated: 2026-12-30 (0.6.0)
Baseline commit: `fd896ef` (merge of disc images)

This is the detailed working checklist; [`roadmap.md`](roadmap.md) is the
overview, organized into milestones that match the GitHub milestones. Two
lists hold their own checklists and are not repeated here: the
[graphics list](graphics.md) and the [known slow spots](performance.md).
Finished work is in the [changelog](../CHANGELOG.md).

## Current status

- `tools/check.sh` passes: 540 VM tests, 237 GX tests, 57 launcher tests,
  12 file manager tests and 56 Python tests. (The launcher count includes the
  icon tests, which need libpng.)
- 17 of the 20 programs on the [homebrew list](homebrew.md) are usable on a
  retail Wii U (2026-12-27).
- 16 of the 20 features on the [graphics list](graphics.md) are done (0.5.0).
- LibreShop 0.2 installs an app on a retail Wii U, and the app starts from
  the launcher (2026-12-21).
- The graphical menu runs on a Wii U with its compatibility labels, and Aroma's
  screenshot plugin works in it and in programs (2026-12-26, 0.4.1).
- On a Wii U, WADs are installed from the menu, two WiiWare titles are played at about
  a third of full speed and a third one draws at 2-4% (2026-12-29). A disc game is
  played at 53% (2026-12-30).

### Milestones

| Milestone | Exit criterion |
|---|---|
| M1 Textured graphics | Open. `gx_libogc_textured` draws with the expected colours on a Wii U (2026-12-14); no comparison with Dolphin is recorded |
| M2 Speed | Open. 21.9 MIPS and 41.6 fps in `gx_cpu_bench` for 0.2.0, 21.86 MIPS for 0.2.1; 60 fps needs about 32. Not measured since |
| M3 Wii Remote input | Met: `wpad_test` shows the GamePad's buttons (2026-12-17), touch and tilt (0.4.0) on a Wii U |
| M4 Homebrew compatibility | Met: 16 programs usable, 15 needed (2026-12-22). Issues #17, #18 and #21 are open |
| M5 Disc boot | Met: a game started from a WBFS image is played on a Wii U (2026-12-30). Issue #25 is open |
| M6 First release | Met: 0.3.0 and later install from one package and start from a menu |

### Speed on a Wii U

| Program | Result |
|---|---|
| `gx_cpu_bench` | Interpreter 3.98 MIPS, 7.45 fps, about 310 Wii U cycles per guest instruction (2026-12-13); recompiler with chaining 22.39 MIPS, 42.47 fps (2026-12-16) |
| Tetwiis | 65 MIPS and 72% of a Wii in play (54-93%) with the 0.4.0 speed work (2026-12-22); 40 MIPS and 45% just before it |
| OpenHCL | 27.8 MIPS, 97% of full speed over 323 s, about 45% of the guest's core idle (2026-12-21); 93% in the run for the 0.4.0 notes |

The homebrew list has the speeds of the other programs, and
[ADR 0009](decisions/0009-same-isa-block-recompiler.md) the history of the
recompiler.

## Open: graphics (M1)

The [graphics list](graphics.md) has the 20 features to finish and the order of
work. Issues #5 and #127 to #130 and, for copies, #9 follow them. Beside it:

- [x] Check a program that culls, such as Neverball, on a Wii U.
- [x] Try SuperTux Wii on a Wii U: played on 2026-12-27, after a lost PE finish
      interrupt and a loading picture that turned black were fixed.
- [x] Recheck the ASCII Odyssey hang: it ran for 350 seconds on 2026-12-27, after
      the lost interrupt was fixed.
- [ ] Compare `gx_libogc_textured` with Dolphin, for M1's exit criterion.
- [ ] Load stored shaders before the compiler's own start-up, to hide a cold
      SD card.
- [ ] Fill the shader cache ahead of time (issue #36).
- [ ] Dolphin skips vertices with position index 0xFF or 0xFFFF; this is not
      done, and not verified on hardware.
- [ ] Check the reserved position and texture coordinate formats 5 to 7, which are
      read as floats, on hardware.
- [ ] Make the colour of the bars beside the picture a setting. They show the
      blue debugging background.

## Open: programs and compatibility (M4)

- [ ] Run a Wii file manager such as WiiXplorer or GodMode Wii (issue #133).
      Until then `tools/wiiprogs/file_manager` stands in; it works on the host VM,
      in Dolphin and on a Wii U.
- [ ] Find why FCE Ultra GX stops on the host VM.
- [x] Check on a Wii U that Neverball shows its ball (2026-12-27: it does, at about 10%
      of a Wii's speed in a level).
- [ ] Find what makes some parts of 240p Test Suite slow (44-96% of a Wii).
- [ ] SnakeWii drops sound on a Wii U (`audio dropped=8298` in 24 s).
- [ ] Wii-Tac-Toe runs at 1 to 53 fps on a Wii U, 4.5 on average, with the
      CPU 99% busy. It averages 3 million instructions and 4,000 GX points a
      frame, so it probably draws its text one pixel at a time.
- [ ] Make ClassiCube playable: 2-16% of a Wii in a world on a Wii U, about
      137,000 vertices a frame ([3D shapes](performance.md#3d-shapes)).
- [ ] LibreShop 0.3 stops at "Network configuration failed" on the host VM;
      it opens `/dev/net/ip/top` twice and vIOS refuses the second.
- [ ] A server that closes a download and then resets it can still look like
      a failed download to a slow guest (LibreShop then skips extracting).
      Report the end of the stream when the peer had already closed it.
- [ ] Listen to the sound after the HOME Menu.
- [ ] Guest threads: test programs with threads, mutexes, condition variables
      and sleeps (issue #18).

## Open: CPU and recompiler (M2, M4)

- [ ] Measure `gx_cpu_bench` again on a Wii U.
- [ ] Profile the interpreter and remove its hot spots (issue #10).
- [ ] Measure the GX worker's gain: the speed with `VM_GX_THREAD` 0 and 1. In
      Tetwiis it cost the guest 0.2% in waits.
- [ ] Measure the emitter's `optimise` flags on a Wii U; then consider shorter
      slow paths.
- [ ] Measure the jump table for indirect branches on a Wii U with Flappy Wii,
      which is not on the homebrew list (35% of a Wii without it).
- [ ] Measure `draw_ms` again on a Wii U, now that unchanged pictures are not
      redrawn.
- [ ] `psq_st` still takes 3% in the helper: find which form it is (integer
      type, or the GX pipe).
- [ ] Correct the interpreter where `fp_probe` showed it wrong: rounding
      mode, NaN results, the 25-bit C operand, FX/FR/FI (ADR 0009, issue #21).
- [ ] `ps_cmp*` in the interpreter copies XER[SO] into CR and leaves FPCC
      alone, unlike the architecture.
- [ ] `divw`, the MSR and less common SPR moves, and the rest of the
      [recompiler's slow spots](performance.md#recompiler).

Done: Broadway's estimate tables, enabled FP exceptions, paired singles and
FPSCR status in the interpreter; integer, scalar and paired-single code run
natively, except what ADR 0009 lists.

## Open: input and settings

- [ ] Hexaswiiper lost 24 shapes in 733 frames (`dropped_draws`, 2026-12-27),
      probably at the old limit of 512 draws a frame. It is 2048 now: play it
      again and read `gx_draws` in `vm_test.txt`.
- [ ] YahtzWii's buttons show parts of other labels (2026-12-27). Likely cause:
      it writes several labels to one texture in a frame, and each texture is
      read once, when the frame is complete.
- [ ] A copy that clears the EFB clears all of it, not only what it copied.
- [ ] Check a real Wii Remote's acceleration and infrared dots on a Wii U
      with `wpad_test`; the GamePad's touch and tilt work.
- [ ] Check on a Wii U that sideways tilt feels right.
- [ ] Settings for one program, so that one can do without the Nunchuk.
- [ ] Wii MotionPlus in the virtual remote, for the gyroscopes of the GamePad
      and of real remotes. Skyward Sword does not go on without one.
- [ ] The virtual remote's memory: keep what a program writes there, and give the
      calibration its checksum.
- [ ] Classic Controller.
- [ ] More than one Wii Remote: all four channels are read, but only slot 0 has a
      virtual remote the guest can see.
- [ ] Mixing the GamePad with a real Wii Remote, or switching between them.
- [ ] Pro Controllers, and what Bloopair makes look like one: the Wii U turns them
      away, because Tucuxi does not call `WPADEnableURCC()`. After 0.5.0: a first
      version is on the branch `claude/pro-controller`; with it, pressing HOME
      froze the Wii U. No program had been started, so look at the menu first.
- [ ] Later: move the pointer with a stick, for controllers without a touchscreen,
      and a button that switches the right stick between the Nunchuk and the
      pointer while a program runs.

## Open: IOS, storage and disc boot (M4, M5)

- [ ] Run `isfs_probe` on a Wii U against the SD-card NAND (issue #17).
- [ ] `/dev/fs`: owner and permission checks, and attributes that persist
      across runs.
- [ ] Disc images (issues #22 and #23, [disc images](disc-images.md)): ISO and
      WBFS, partitions, `/dev/di` and the apploader work in `run_guest`. Skyward
      Sword draws and plays sound there, and asks for a Wii MotionPlus. Another
      game reaches its title and file menu.
- [ ] `ES_LaunchTitle`: load another IOS, and start another program of the same
      disc, as games do for the Wii MotionPlus video. It fails now.
- [x] Discs on the Wii U (2026-12-30): a game started from the menu's tab saves and
      plays into its first game with correct pictures, at 50 to 79% of full speed.
      Reading and decrypting 16 MB took 2 of 382 seconds.
- [ ] Speed of disc titles: scenes held at 30 or 15 frames a second, where the guest
      waits for a free frame (`publish_wait_ms`: 126 of 797 seconds in one session, and
      half of the time in its talking scenes). Decoding textures at publish took
      another 100 (`textures_ms`). Two pictures failed to decode in one session: find out why.
- [ ] ES: title lists and TMD views (issue #25). The title ID and device ID, the
      data directory, ticket views and an installed title's contents work.
- [ ] REL modules: imports from other modules, exports by name and
      `OSLinkFixed`. Self-contained modules link and run (`rel_probe`).
- [ ] USB storage. Discs on a FAT32 or exFAT drive are in the menu and start, reading
      only; a game ran from an exFAT stick on a Wii U, reading as fast as from the SD
      card (about 13 MB/s). Next: show in the list which drive an image is on, and keep a
      disc's settings by its ID, not its file's name, so that they hold for both copies.
      Later: drives formatted as WBFS, NTFS, and the drive as the guest's own.
- [ ] Discs over the network (idea, not planned yet): read an image from a computer, over
      FTP or a protocol made for reading at any offset, such as HTTP with ranges. It needs
      reads in the background and a cache first.
- Playing from the console's own disc drive: set aside. Wii U mode knows a Wii disc
      but gives none of its data (`disc_probe`, 2026-12-30).
- [ ] Network: `poll`/`select` (not implemented), IPv6, `/dev/net/wd`, and name
      lookups, which block the emulator while the host's resolver answers.
- [ ] Sound: GameCube AX lists and the AI's own interrupt.
- [ ] Use the profile of a WiiWare title on a Wii U for the recompiler.
- [ ] Install channels from the menu, into a NAND kept in one checked file
  ([ADR 0020](decisions/0020-nand-file-and-installer.md)). The VM and the menu
  use the file, and the menu moves an existing folder into it. The console's Wii mode channels and keys can be read
  (`vwii_probe`). The menu installs WADs (`cpu/src/wad.c`), 22 MB in
  8 s on a Wii U. Next:
  Wii mode, removing, and taking saves out and in.
- [ ] Provide the system font. Two WiiWare titles draw their save prompts with
  the font in the Wii's boot ROM, read over EXI, which is not emulated: they
  get a font header of garbage and the prompts are empty boxes. It needs an EXI
  ROM device and a font of our own in the ROM's format, not Nintendo's.
- [ ] Make a WiiWare title (WPCE) faster: it reaches its first fight on a Wii U,
  at about 3 frames a second. The GX core is no longer what it waits for. Of 345 ms
  a frame on the guest's core, about 115 is drawing, mostly the copy of the
  finished frame (docs/performance.md), 90 is helpers (`psq_l`, `mtspr`,
  `psq_st`) and 95 the title's own code.
- [ ] Make room for more texture coordinates in a frame
  (`GX_FRAME_MAX_TEXCOORD_SETS`, 393,216): WPCE wants 403,028 at its title screen
  and more in a fight, and loses its last draws, 2455 in 156 s. Reports should say
  which limit a draw was dropped for.
- [ ] `run_guest`: a WiiWare title (WPCE) waits forever before its first picture
  unless GX is decoded on a thread (`WII_GX_THREAD=1`). Find what a draw done that
  is raised at once breaks.
- [ ] End the run when a title asks for the Wii Menu (`ES_LaunchTitle`): it now
      stays on a black screen until HOME is pressed.
- [ ] ES: a title that returns to the Wii Menu (`ES_LaunchTitle`) should end the
      run. The call is not supported.

## Open: platform and tooling

- [ ] Launcher: subfolders, ELF and REL files outside app folders, recent
      programs, and pointing with a Wii Remote.
- [ ] Leave CPU time for system threads: FTP stalls while `vm_test` runs.
- [ ] In-app debug server ([design](cpu-side.md#85-debug-interface-planned)).
- [ ] Aroma and MCP bridge.
- [ ] Hardware test-kit batching so one trip covers several milestones.

## Progress model

[`progress.json`](progress.json) holds the weighted manifest and
[`progress.md`](progress.md) the report made from it: 68.2% overall. The
percentages count checklist items, not whether a game is playable. The
homebrew list has the playable programs.

## Recommended next action

Work through the [graphics list](graphics.md), next with
indirect textures (9). 16 of its 20 features are done, and SuperTux
Wii shows a correct picture.
Speed is not a release of its own: the [known slow spots](performance.md) are
fixed when other work reaches that part of the code.
