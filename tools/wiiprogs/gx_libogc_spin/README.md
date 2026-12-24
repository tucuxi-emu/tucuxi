# gx_libogc_spin — live GX animation fixture

Draws 3600 frames through the libogc GX API: a vertex-coloured triangle
turning 2 degrees per frame over a static quad, with `GX_DrawDone` after each
frame. No VIDEO setup, so only the GX device path is exercised. It writes the
number of frames drawn to `0x80001000` and exits with `sc`.

This is the hardware test for the Wii to Wii U graphics path: copied to
`sd:/wiiu/vm/test.dol`, `vm_test` (built with gxToGx2) shows
the triangle spinning on the TV and the GamePad. `vm_test` shows at most
one guest frame per display refresh and makes the guest wait for it, so the spin
takes a minute at 60 Hz if the guest keeps up.

## Build

```sh
./build.sh
```

## Host check

```sh
../../../cpu/build/run_guest gx_libogc_spin.dol 2000000000 0x80001000
```

Expected: `halt: sc`, `gx frame completed=3600`, two draws per frame (a quad
and a triangle, 7 vertices) and `mem[0x80001000] = 0x00000E10`.
