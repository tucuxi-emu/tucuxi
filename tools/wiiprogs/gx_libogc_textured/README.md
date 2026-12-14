# gx_libogc_textured — indexed arrays and textures through libogc

A Wii executable that draws two triangles through the libogc GX API, then
exits with `sc`. Positions and colours come from indexed vertex arrays
(`GX_SetArray`, `GX_INDEX8`), stored in the reverse of draw order so that an
index that is ignored shows up. The first triangle samples an 8x8 RGB5A3
texture in map 0. The second samples an 8x4 CI8 texture in map 1, whose
RGB5A3 palette is loaded with `GX_LoadTlut`. Both use TEV `GX_MODULATE`, with
blending and a depth test enabled. Like `gx_libogc_triangle`, it does no
VIDEO setup.

## Build

```sh
./build.sh
```

Outputs `gx_libogc_textured.dol` and `.elf` in this directory.

## Host check

```sh
../../../cpu/build/run_guest gx_libogc_textured.dol 20000000
```

Expected: `halt: sc` (about 254,000 instructions) and
`gx frame completed=1 last draws=2 vertices=6 dropped=0`. The first vertex
has clip position (0, 0.5) and colour 255,0,0,255: array index 2 for the
position and index 0 for the colour. Its texture coordinate after texgen
(`GX_TG_MTX2x4` from `GX_TG_TEX0` through `GX_IDENTITY`) is `tex0=(0.500,0.000,1.000)`.

`run_guest` prints each draw's state. Draw 0 uses state 0 and draw 1 state 1;
both have one stage with the `GX_MODULATE` inputs (`color=15,8,10,15
alpha=7,4,5,7`), SRCALPHA/INVSRCALPHA blending (`src=4 dst=5`) and a LEQUAL
depth test (`zfunc=3`). State 0 samples map 0, 8x8 format 5 (RGB5A3) at the
guest's `s_rgb5a3`; state 1 samples map 1, 8x4 format 9 (CI8) at `s_c8`,
repeating, with its TLUT at TMEM 0x40000 in RGB5A3 (`llvm-nm` on the `.elf`
gives the addresses). The TLUT load moves 512 bytes (libogc's default
`GX_TLUT_256` region) into TMEM (`gx tlut loads=1 copied=1 failed=0`).

Each map's first row is decoded and printed as RRGGBBAA. Map 0 is the
checkerboard's first white and red blocks (`FFFFFFFF` x4, then `FF0000FF`
x4). Map 1 goes through the palette: entries 0-7 of the black-to-green RGB555
ramp, green `2i` expanded to 8 bits (`000000FF,001000FF,002100FF,...,007300FF`).
CI checks these lines.

## On a Wii U

With `vm_test` (TEV shaders, 2026-12-14): the second draw covers the first,
so the screen shows one triangle with the CI8 texture through its palette,
modulated by the vertex colours: black-to-green bands, brightest towards the
bottom-left (green) vertex, fading to black at the red top and blue right,
over the dark green background of a guest that exited through `sc`. Every
draw used its TEV shader (`fallback_draws=0`).
