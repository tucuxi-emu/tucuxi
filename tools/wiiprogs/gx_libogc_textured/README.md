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

Expected: `halt: sc` (about 235,000 instructions) and
`gx frame completed=1 last draws=2 vertices=6 dropped=0`. The first vertex
has clip position (0, 0.5) and colour 255,0,0,255: array index 2 for the
position and index 0 for the colour.

The texture and TEV state is in `wii_gpu`'s BP shadow (`gpu.builder.bp`).
`run_guest` does not print it yet. When checked with a local build that
printed it, the shadow matched the guest's `s_rgb5a3`, `s_c8` and
`s_palette` addresses (`llvm-nm` on the `.elf`): map 0 is 8x8 format 5, map 1
is 8x4 format 9 with a TLUT at TMEM 0x40000 in RGB5A3, and the TLUT load
moves 512 bytes (libogc's default `GX_TLUT_256` region). Stage 0 has the
`GX_MODULATE` inputs, the blend is SRCALPHA/INVSRCALPHA and the depth test
is LEQUAL.
