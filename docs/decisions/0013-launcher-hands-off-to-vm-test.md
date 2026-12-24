# 0013: The launcher is a menu that hands the program to vm_test

Status: accepted. Supersedes the part of ADR 0008 that has the launcher
host the VM itself. The launcher drawing with OSScreen, and never touching GX2,
is superseded by [ADR 0018](0018-menu-drawn-with-gx2.md).

## Context

ADR 0008 built the launcher as a second VM host beside `vm_test`, on the same
`lib/` code: a menu drawn with OSScreen, and for each run a fresh
`vm_machine`, `vm_display` and `vm_runner` in the same process. On hardware
this kept producing bugs that `vm_test` never had, all in the launcher's own
copy of the host loop:

- OSScreen and GX2 cannot share the scanout, so the menu gave its buffers
  back before each run and took them again after; it freed them to the
  wrong heap.
- `WHBGfxShutdown()` leaves WHBGfx's ProcUI callbacks registered, so HOME
  after a run called GX2 after it had shut down.
- On exit the menu touched OSScreen's display registers after ProcUI had
  released the foreground, and crashed the console.
- The run loop never read the GamePad, so apps (LibreShop) got no input and
  looked frozen; the step budget for test programs also stopped apps.

Each fix brought the launcher closer to what `vm_test` already does, and
`vm_test` is the host that is tested and measured. The user proposed making
the launcher a separate app that prepares the SD card and starts the app
that contains the VM.

## Decision

The launcher only lists programs and starts `vm_test`:

1. It scans the guest's `sd:/apps` (`wii_homebrew_scan()`) and the DOLs in `sd:/wiiu/vm`
   as before.
2. For the chosen program it writes a launch request (`wii/homebrew.h`,
   `wii_launch_format()`) to `sd:/wiiu/vm/launch.txt`: the host path of the
   DOL or ELF, its argv (for an app, the Homebrew Channel's
   `sd:/apps/<folder>/boot.dol` and the `meta.xml` arguments) and the bundle
   to return to.
3. It starts `wiiu/apps/vm_test.wuhb` with Aroma's RPX loader
   (`RL_LaunchHomebrew`, found with `OSDynLoad`, so the build needs no
   Aroma library or image change; `lib/include/vm/launch.h`).
4. `vm_test` takes the request at boot and removes the file, so a program
   that crashes it does not start again. Without a request it runs
   `sd:/wiiu/vm/test.dol` as before.
5. When the guest stops, `vm_test` starts the return bundle (the launcher);
   ProcUI then ends `vm_test`, which syncs the guest's SD card on the way
   out. HOME still leaves to the Wii U Menu. Leaving that way
   stops programs before they close their files, so the GamePad's TV button
   is the Wii Remote's HOME, on which most programs exit and come back here.

The launcher no longer links the VM's GX library and never touches GX2.

## Consequences

- One VM host to get right. GamePad input, HOME handling, the recompiler
  option, the shader store and the result files apply to every program,
  however it was started.
- Every run is a fresh process, so the guest gets all the memory there is
  and nothing leaks from one run into the next.
- Starting a program costs a process switch (about two seconds), and so
  does coming back.
- Both apps must be in `sd:/wiiu/apps` under their usual names, and Aroma's
  RPX loader must be loaded (it is in every Aroma setup). If it is missing,
  the launcher says so on its status line.
- A program that never stops does not come back by itself; HOME leaves
  `vm_test` as before. `exit()` in a libogc program does come back, through
  the return stub in the boot information.
- The launch request is a plain text file, so it can be written by hand or
  by another tool to start a program in `vm_test` with arguments.

Verified on the console: argv probe started from the launcher ran in
`vm_test` with its argv (`r3=00002111`) and came back to the launcher;
LibreShop runs and responds to the GamePad.
