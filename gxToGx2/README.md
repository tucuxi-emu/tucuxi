# gxToGx2

GX-to-GX2 translation layer for Tucuxi.

Status: a libogc GX triangle goes all the way from the guest to GX2. Capture,
decoding, the XF position transform and frame building are host-tested; the
fixed-shader GX2 renderer builds for the Wii U and is used by the parent's
`vm_test`. Indexed vertex attributes resolve through a caller-supplied memory
callback, GX textures decode to RGBA8 and the BP texture/TEV/blend state is
shadowed, all host-tested; none of that reaches GX2 yet. TEV lowering and
EFB copies other than to colour textures at full size are still to come.

The design and phased plan are in [`docs/phase4-gx2.md`](../docs/phase4-gx2.md).

## Responsibility

This module owns:

- GX FIFO and display-list capture;
- GX CP/XF/BP state decoding;
- vertex descriptor and attribute conversion;
- TEV-to-Latte pixel shader lowering;
- GX texture/palette conversion and caching;
- GX2 draw and render-state emission;
- EFB-to-scan-buffer presentation.

It does not own the guest CPU, IOS, or the virtual memory implementation. It
consumes immutable snapshots from the VM and runs its GX2 context on the
renderer core described in `docs/decisions/0002-core-allocation.md`.

## First milestone

Capture a libogc GX triangle, normalize the command stream, and replay it
through GX2 with a fixed vertex/pixel shader. No retail content or generic TEV
support is required for that milestone.

## What builds today

The host-testable part of the module builds without wut and runs in a plain
C99 toolchain:

- `include/gx/cp_state.h` — shadow of the CP state that sizes and interprets
  vertices: vertex descriptors (VCD), the eight vertex attribute tables
  (VAT A/B/C) and the array base/stride registers. Provides normalized
  attribute descriptions and the vertex size for a VAT.
- `include/gx/fifo.h` — decoder for GX FIFO and display-list byte streams. It
  frames every opcode class, reports each command through callbacks, sizes
  primitive commands from the CP state, limits display-list nesting and
  optionally enforces a command budget.

- `include/gx/capture.h` — capture of commands written through the write-gather
  pipe at `0xCC008000`. The pipe is a byte stream: 8-, 16- and 32-bit writes
  append their bytes in order, which is how libogc emits commands. `gx_mmio` is the Broadway MMIO hook that feeds a
  caller-owned buffer and answers command processor reads; `gx_fifo_capture_drain`
  decodes complete commands and keeps a partial one until it finishes. `gx_trace`
  is a decoder that only counts commands by class, for command dumps.

- `include/gx/vertex.h` — converts one raw vertex's directly supplied attributes
  (matrix indices, position, normal/tangent/binormal, colors, texture
  coordinates) into normalized floats, applying fixed-point shifts and color
  encodings. `gx_vertex_decode_indexed` also resolves indexed attributes
  (8/16-bit indices, index-3 normals) through a `gx_memory_read` callback, so
  the library itself never touches guest memory.

- `include/gx/texture.h` — decodes GX textures (I4, I8, IA4, IA8, RGB565,
  RGB5A3, RGBA8, C4, C8, C14X2 with a TLUT, CMPR) from their tiled big-endian
  layout to linear RGBA8, following Dolphin's software decoder.

- `include/gx/bp_state.h` — BP register shadow with the write mask applied,
  and decoders for gen mode, TEV stages (combiners, order, konst selects,
  swap tables), TEV/konst registers, texture maps, TLUT loads, blend, depth
  and alpha test. With TMEM from `gx_frame_builder_set_tmem`, the frame
  builder copies each TLUT load's palette into it, and
  `gx_frame_builder_decode_texture` decodes a texture map from guest memory,
  colour-indexed formats through that palette.

- `include/gx/xf_state.h` — shadow of the transform unit: position and
  texture matrices, post-transform matrices, viewport, projection and texgen
  registers. `gx_xf_transform_position` takes an object-space position
  through the position matrix, the perspective or orthographic projection and
  the viewport (relative to the 640x528 EFB) to clip space, with GX's [-w, 0]
  depth range remapped to GX2's [-w, w]. `gx_xf_texgen` generates a texture
  coordinate the way XF does for a regular texgen: source row, input form,
  2x4 or 3x4 texture matrix, and the dual-tex post matrix.

- `include/gx/draw.h` — frames: a builder on the decoder that decodes every
  primitive with `gx_vertex_decode`, transforms it, generates its texture
  coordinates, and appends it to a shared clip-space vertex pool, one draw per
  GX primitive. Each draw names a `gx_draw_state` decoded from the BP shadow
  (TEV stages, the texture maps they sample, TEV registers, swap tables,
  blend, depth, alpha test, cull); consecutive draws with equal state share
  one. With `gx_frame_builder_set_memory` it resolves indexed attributes.
  Frames serialize to packet version 3 (`GXP1`, big-endian) for offline
  replay.

- `include/gx/shader_id.h`, `shader_cache.h`, `shader_store.h` — the shader
  cache's host-testable parts (ADR 0004, ADR 0007). A shader ID is the
  canonical part of a draw state that decides its pixel shader's code, with
  equivalent setups normalized together (unread selections dropped, swap
  tables by contents, texture maps as sampler slots in order of first use).
  `gx_shader_cache` is a lock-free table and compile FIFO for the thread
  that owns GX2: a new shader is queued once, a failed one is not retried.
  The shader store is the append-only file of compiled shaders, versioned by
  shader ID layout, generator and compiler, with each entry's source and a
  CRC-32; its reader stops cleanly at a cut-short or corrupt tail.

- `include/gx/texture_image.h`, `texture_cache.h` — the identity of a GX
  image (address, size, format, palette; not the sampler), the mip chain it
  can have and how many levels its LOD range asks for, and the cache of
  images the renderer holds across frames, with LRU replacement.
  `gx_frame_textures_build_cached()` skips decoding images already held.

- `include/gx/cull.h` — GX's GEN_MODE cull mode to GX2's rasterizer state.
  The front face is a compile-time constant fixed by a hardware test; until
  then culling is off.

- `include/gx/gx2_renderer.h` (Wii U only, not in the host build) — draws a
  frame with a fixed position/colour shader, the EFB shown 4:3 in each render
  target; keeps its textures across frames and generates mips on upload.

The parent's `run_guest` attaches the capture hook and prints a GX command
histogram after a run (`WII_GX_TRACE=<file>` also writes the bytes the
decoder could not account for).

The decoder never reads guest memory. A display list is reported to the caller,
which fetches the bytes from an immutable snapshot and feeds them back through
`gx_fifo_decode_list()`. That keeps the renderer free of live guest pointers.

Frame sizes follow Dolphin's `OpcodeDecoder`, which matches the hardware
stream emitted by libogc and the official SDK.

## Build and test

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

`tools/check.sh` at the repository root runs the same steps.

The parent's `wii_gpu` device (`cpu/src/gpu.c`) feeds display lists and indexed
XF loads from guest memory into this decoder.

## Not implemented yet

- lighting and TEV lowering beyond GLSL generation (see the parent's ADR
  0004), and culling until its front face is fixed on hardware (`gx/cull.h`,
  `tools/wiiprogs/gx_cull`);
- scissor and the remaining BP raster registers;
- normal scaling (direct and indexed normals are left unscaled);
- Half-size, intensity and depth EFB copies, and the real XFB size.
