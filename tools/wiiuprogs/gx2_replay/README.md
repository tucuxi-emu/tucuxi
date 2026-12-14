# gx2_replay — first GX2 replay target

A minimal GX2 renderer that replays a normalized GX frame from
`content/triangle.gxp`: one vertex-coloured triangle drawn by the libogc GX
fixture and captured by the VM. The target code is deliberately separate from
`gx2_triangle` so the renderer and the toolchain smoke test do not diverge.

## Build

```sh
./build.sh
```

Outputs `build/gx2_replay.rpx` and `build/gx2_replay.wuhb` under the pinned
devkitPro image.

## Content

`content/triangle.gxp` is a frame captured from the libogc guest, in packet
version 3 (clip-space vertices, texture coordinates and draw states; see
`gxToGx2/include/gx/draw.h`). Regenerate it
with:

```sh
WII_GX_PACKET=tools/wiiuprogs/gx2_replay/content/triangle.gxp \
  cpu/build/run_guest tools/wiiprogs/gx_libogc_triangle/gx_libogc_triangle.dol 50000000
```

## Scope

- fixed vertex/pixel shader;
- packet version 3 loading and validation (draw ranges checked against the
  vertex pool, draw states against the state count); the states and texture
  coordinates are skipped;
- every draw of the frame, with the GX primitive mapped to GX2;
- clip-space positions straight from the capture, the EFB shown 4:3;
- TV and GamePad draws;
- no textures, TEV translation or EFB copy.

`vm_test` uses the same path live, with the renderer from
`gxToGx2/src/render`; this app keeps its own small packet reader and does not
link the library.
