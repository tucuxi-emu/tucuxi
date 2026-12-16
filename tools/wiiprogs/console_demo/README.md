# console_demo — libogc console demo

A small libogc console program, written for this project, that shows Tucuxi
running Wii homebrew. It sets up video with `VIDEO_Init`, prints through
libogc's framebuffer console, and every retrace updates a frame counter, a
clock and a bouncing marker, so a running program is easy to tell from a
still picture. It needs no input and never exits. The 0.1.0 preview ships it
as the sample `test.dol`.

## Build and host check

```sh
./build.sh
WII_XFB_DUMP=screen.ppm ../../../cpu/build/run_guest console_demo.dol 150000000
```

Expected: `unsupported instructions=0`, a `vi:` line with about 148
interrupts and a 640x480 interlaced picture, and `screen.ppm` showing the
demo's text with `Frames:` near 146. The first host run found `mcrf`
missing from the interpreter (newlib's `vfprintf` uses it).

## On the Wii U

Copy `console_demo.dol` to `sd:/wiiu/vm/test.dol` and launch `vm_test`.

The `.dol` links libogc; a binary distribution must include libogc's
licence (see `THIRD_PARTY.md` at the repository root).
