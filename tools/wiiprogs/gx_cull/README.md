# gx_cull — the front-face and cull-mode test

A Wii executable that draws four quads side by side, one per GX cull mode,
each over a 2x2 texture of four coloured texels, then holds the picture and
exits with `sc`. It settles two questions the GX2 renderer depends on:

1. **Which winding does each side cull?** The quads are wound counter-clockwise
   as seen by the viewer. libogc's `gx.h` says that GX's front faces are the
   clockwise ones, so on a Wii `GX_CULL_BACK` should hide its quad and
   `GX_CULL_FRONT` should not. Tucuxi has to show the same.
2. **Is the image mirrored on the way to the screen?** The top row is magenta
   on the left and cyan on the right, in the texture's own order. If cyan
   appears on the left on the Wii U, the translation mirrors the image, which
   also flips the apparent winding.

The comments in `source/main.c` call the quads clockwise and name columns 2 and
3 the other way round. The table below is what the program does.

## Layout

Four columns, left to right, each with its cull mode:

| Column | `GX_SetCullMode` | Expected on a Wii |
|---|---|---|
| 1 | `GX_CULL_NONE` | the quad, always |
| 2 | `GX_CULL_FRONT` (1) | the quad |
| 3 | `GX_CULL_BACK` (2) | nothing |
| 4 | `GX_CULL_ALL` | nothing |

The quad is a triangle strip over a 2x2 RGB5A3 texture, `GX_REPLACE` with
texgen `GX_TG_MTX2x4` from `GX_TG_TEX0`, no depth test or blending. Like
`gx_libogc_triangle` it does no VIDEO setup.

## Build

```sh
./build.sh
```

Outputs `gx_cull.dol` and `.elf` in this directory.

## Host check

```sh
../../../cpu/build/run_guest gx_cull.dol 20000000
```

Expected: `halt: sc` (about 18,250,000 instructions), `gx frame completed=1
last draws=4 vertices=16 dropped=0`, cull modes `0, 2, 1, 3` on states 0-3
(the GX register's numbers: libogc writes `GX_CULL_FRONT` as 2 and
`GX_CULL_BACK` as 1), and
`texels=FF00FFFF,00FFFFFF`: magenta then cyan on the top row.

The instruction count is almost all the hold loop that keeps the picture up;
it is a fixed count so the run ends by itself.

## On a Wii U

A normal build of `vm_test` does not cull, so it shows all four quads. That run
checks only the mirroring. To check the culling, set `GX_CULL_VERIFIED` to 1 in
`gxToGx2/include/gx/cull.h`, build `vm_test`, copy the `.dol` to
`sd:/wiiu/vm/test.dol` and compare the picture with the table. If columns 2 and 3
are the wrong way round, change `GX_CULL_FRONT_FACE` and run it again. From
reading the code, that is likely: the present value, `GX2_FRONT_FACE_CCW`, takes
these quads for front faces. Record what appears in `docs/hardware-testing.md`.

Running the `.dol` on a Wii or in Dolphin confirms the table itself, which comes
from libogc's documentation and has not been checked.
