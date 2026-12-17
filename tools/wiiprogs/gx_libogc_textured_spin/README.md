# gx_libogc_textured_spin — textures and TEV on screen

A Wii executable that draws 600 frames of textured, TEV-lit geometry through
the libogc GX API, then exits with `sc`. It is `gx_libogc_textured` turned
into an animation, so a console or emulator shows the result long enough to
inspect instead of a single frame that is gone in a refresh.

Two triangles rotate in opposite directions side by side. The left one
samples the 8x8 RGB5A3 checkerboard in map 0; the right one samples the 8x4
CI8 texture in map 1 through its RGB5A3 palette. Both use TEV `GX_MODULATE`
with indexed vertex colours, blending and a depth test. Positions and
colours still come from `GX_INDEX8` arrays stored in the reverse of draw
order. Like `gx_libogc_triangle`, it does no VIDEO setup: `vm_test` presents
the completed frames.

## Build

```sh
./build.sh
```

Outputs `gx_libogc_textured_spin.dol` and `.elf` in this directory.

## Host check

```sh
../../../cpu/build/run_guest gx_libogc_textured_spin.dol 20000000
```

Expected: `halt: sc`, `gx frame completed=600`, and draw states alternating
between map 0 (RGB5A3, `format=5`) and map 1 (CI8, `format=9` with
`tlut=0x40000/2`). Each frame has two draws of three vertices.

## On a Wii U or Cemu

Copy the `.dol` to `sd:/wiiu/vm/test.dol` and run `vm_test`. For about ten
seconds the TV and GamePad show two rotating triangles:

- left: white/red checkerboard modulated by the vertex colours;
- right: black-to-green palette ramp, brightest towards the bottom-left
  vertex, fading to black at the red top and blue right;
- both over `vm_test`'s dark green "guest exited" background once the
  fixture stops.

If the screen shows only smooth vertex-colour gradients, the draw used the
fixed fallback shader rather than the TEV shader (check `draw` in
`sd:/vm_shaders.txt`: `fallback_draws` should be 0).
