# gx_cull — the front-face and cull-mode test

A Wii executable that draws four quads side by side, one per GX cull mode,
each over a 2x2 texture of four coloured texels, then holds the picture and
exits with `sc`. It answers the two questions the GX2 renderer cannot answer
without hardware:

1. **Which face does GX cull, in terms of a winding?** The quads are wound
   clockwise as seen by the viewer. Whichever of `GX_CULL_BACK` and
   `GX_CULL_FRONT` hides its quad names the face a clockwise winding is in
   GX's terms.
2. **Is the image mirrored on the way to the screen?** The top row is magenta
   on the left and cyan on the right, in the texture's own order. If cyan
   appears on the left on the Wii U, the translation mirrors the image, which
   also flips the apparent winding.

## Layout

Four columns, left to right, each with its cull mode:

| Column | `GX_SetCullMode` | Expected |
|---|---|---|
| 1 | `GX_CULL_NONE` | the quad, always |
| 2 | `GX_CULL_BACK` | the quad, or not |
| 3 | `GX_CULL_FRONT` | the opposite of column 2 |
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
(the guest's `GX_CULL_BACK` is 2, as libogc encodes it), and
`texels=FF00FFFF,00FFFFFF`: magenta then cyan on the top row.

The instruction count is almost all the hold loop that keeps the picture up;
it is a fixed count so the run ends by itself.

## On a Wii U

Copy the `.dol` to `sd:/wiiu/vm/test.dol` and run `vm_test`. Record what
appears under the four columns in `docs/hardware-testing.md`, then set
`GX_CULL_VERIFIED` and, if needed, `GX_CULL_FRONT_FACE` in
`gxToGx2/include/gx/cull.h`. Until then the renderer draws every face.
