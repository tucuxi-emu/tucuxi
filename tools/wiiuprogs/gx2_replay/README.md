# gx2_replay — first GX2 replay target

A minimal GX2 renderer that consumes the first normalized GX draw packet from
`content/triangle.gxp`. The packet contains one vertex-coloured triangle from
the GX capture shape; the target code is deliberately separate from
`gx2_triangle` so the renderer and the toolchain smoke test do not diverge.

## Build

```sh
./build.sh
```

Outputs `build/gx2_replay.rpx` and `build/gx2_replay.wuhb` under the pinned
devkitPro image.

## Scope

- fixed vertex/pixel shader;
- serialized packet loading and validation;
- 640×480 GX viewport-to-clip-space conversion in the replay path;
- separate position and colour vertex buffers;
- TV and GamePad draws;
- no textures, TEV translation, EFB copy or guest packet loading yet.

The next revision connects the packet generator to the guest capture path and
adds packet version/state coverage for more GX formats.
