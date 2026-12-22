# wpad_test — Wii Remote button test

A libogc console program, written for this project, that shows which Wii
Remote buttons the guest receives. It starts libogc's WPAD stack, pairs with
the first remote it finds (Tucuxi's default SYSCONF lists no paired remote,
so the guest asks with `WPAD_StartPairing`, again every 10 s while slot 1
stays empty), then every retrace shows:

- how long it has run and the WPAD stack's state;
- whether each of the four slots is connected;
- one box per slot 1 button (D-pad, A, B, 1, 2, +, -, HOME), lit while the
  button is held, with a count of presses;
- the raw held mask (libogc's `WPAD_ButtonsHeld`) and the last button pressed;
- the acceleration in g with the roll and pitch, and the pointer in pixels,
  with a cross drawn where it points.

The press counts make a short tap visible after it is released. It never
exits; HOME is shown like any other button. Only what changed is redrawn, so
the guest is idle for most of each frame, like a game waiting for the
retrace; with idle skipping the measured lag is then about input, not text
drawing.

## Build and host check

```sh
./build.sh
WII_WPAD_BUTTONS=0x0800 WII_XFB_DUMP=screen.ppm \
   ../../../cpu/build/run_guest wpad_test.dol 400000000
```

`WII_WPAD_BUTTONS` takes the model's mask (`cpu/include/wii/wpad.h`, the Wii
U/SDK layout: 0x0800 is A). Expected: `unsupported instructions=0`,
`bt remote: connected=1 ... report_mode=0x33`, and `screen.ppm` showing
Slot 1 connected, the A box lit and `Held mask: 0x00000008` (libogc's A).
A button held from the start counts no press: there is no press edge.
Add `WII_WPAD_POINTER=0.25,0.75` for a pointer near x 160, y 360.

## On the Wii U

Copy `wpad_test.dol` to `sd:/wiiu/vm/test.dol` and launch Tucuxi
(`vm_test`). With no Wii Remote connected on the Wii U, the GamePad drives
remote 1: D-pad, A or R, B or ZR, X as 1, Y as 2, + and -, TV as HOME.
GamePad HOME stays with the Wii U. Touch the picture to move the pointer, and
beside it to point away. Lying flat, the GamePad should read z +1.00 g.

The `.dol` links libogc; a binary distribution must include libogc's
licence (see `THIRD_PARTY.md` at the repository root).
