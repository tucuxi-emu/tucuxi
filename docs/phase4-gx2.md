# Phase 4 — GX to GX2 research and plan

Status: homebrew draws textured 2D and 3D through GX2 on a Wii U (0.4.0). The
20 features still missing or switched off are on the [graphics list](graphics.md), which is the
plan for 0.5.0.
Scope: translating the Wii GX command stream and fixed-function pipeline to
Wii U GX2/Latte. Section 0 is the current state. Sections 1 to 11 are the
research and plan of 2026-12-11, kept for their reasoning; notes mark what was
decided differently.

## 0. Current status

### The path of a picture

1. **Guest.** A program writes GX commands to the write-gather pipe.
2. **Device.** `cpu/src/gpu.c` (`wii_gpu`) captures the pipe writes, decodes
   them as they arrive, follows display lists and indexed XF loads into guest
   memory, and models the pixel engine: draw done raises PE finish (PI bit 10),
   `GX_SetDrawSync` raises PE token (bit 9), and writes to the PE interrupt
   status register acknowledge them. On the Wii U, decoding and frame building run
   on core 0; capture, the PE registers and interrupts stay on the guest's thread
   ([ADR 0016](decisions/0016-gx-decoding-on-another-core.md)).
3. **Translation.** gxToGx2 shadows CP, XF and BP state and builds frames
   (`draw.h`). Each primitive is decoded with its direct or indexed attributes,
   its positions go through the position matrix, the projection and the viewport
   to clip space, its texture coordinates through XF's texgen, and it is appended
   to the frame's vertex pool with the draw state it was made with (TEV, texture
   maps, blend, depth, alpha test, cull). A frame ends at a copy to the XFB.
4. **Textures.** Every GX format is decoded to RGBA8, colour-indexed ones through
   palettes copied into a 512 KiB TMEM shadow. Decoded images are kept across
   frames until the guest changes them. Full-size colour copies of the EFB become
   textures without going through guest memory
   ([ADR 0010](decisions/0010-efb-copies.md)).
5. **Shaders.** Each TEV setup becomes GLSL (`gx/tev_glsl.h`), compiled on the
   console by CafeGLSL on its own thread and kept on the SD card
   ([ADR 0004](decisions/0004-tev-on-latte.md)). Until a draw's shader is ready it
   uses a fixed position and colour shader.
6. **Wii U.** `vm_test` draws each completed frame with `gxToGx2/src/render` on the
   TV and the GamePad, 4:3. `gx2_replay` draws a frame captured on the host (packet
   version 3) without running the guest.

A program that draws no GX shows its XFB instead, converted from YUY2.

### Verified

- `gx_libogc_spin` drew all 3,600 frames on a retail Wii U (2026-12-13), and its
  result file matched the host run exactly: 7,200 primitives, 25,200 vertices,
  3,600 draw-done interrupts and frames, no lost GX bytes.
- `gx_libogc_textured` draws its two textures with TEV `GX_MODULATE` and the
  expected colours on a retail Wii U (2026-12-14). CI checks its decoded state,
  texels and palette on the host.
- Wii-Tac-Toe makes its board with an EFB copy, correct on a Wii U (2026-12-22).
- 16 of the 20 programs on the [homebrew list](homebrew.md) are usable there.

### Not done

Culling is written but off until `gx_cull` has run on a console. Lighting,
register colours, scissor, the program's own mipmaps, logic operations, fog,
indirect and Z textures, and half-size, intensity and depth copies are missing.
The [graphics list](graphics.md) has all of them with the order of work.

### Earlier spike notes

The host side first got a capture path from a raw fixture:

- `tools/wiiprogs/gx_raw_triangle` writes a minimal CP/VAT/triangle stream to
  `0xCC008000` and reaches `sc` in the VM.
- The host capture records 64 bytes and the decoder reports two CP commands,
  one primitive and three vertices.
- `gxToGx2/include/gx/draw.h` normalizes that stream into a `gx_draw_packet`.
- `tools/wiiuprogs/gx2_replay` builds a fixed-shader GX2 target, loads a
  serialized `triangle.gxp`, and consumes the same vertex layout.
- `run_guest` can write the normalized packet with `WII_GX_PACKET`; the
  generated asset is byte-identical to the target's checked-in triangle packet.
- Cemu 2.6 renders the target on TV and GamePad.

The direct libogc `GX_Init` path is in `tools/wiiprogs/gx_libogc_triangle`.
`GX_Init` completes and its command stream decodes (CP, XF and BP loads). The
apparent "re-sending GX state" loop was a guest panic: the interpreter decoded
`psq_l` as `lswi`, which clobbered r13 inside `WriteMtxPS4x3`, and libogc's
reset callbacks then flushed GX forever. A second bug, `fmul` reading frB
instead of frC, hung `GX_SetFog`. The paired-single ALU now covers the
`gu_psasm` matrix helpers; the fixture reaches its draw and emits a primitive.
`GX_DrawDone` then slept forever, because `run_guest` raised the PE finish
interrupt on PI cause bit 30 instead of bit 10 and never modelled its
acknowledgement. With both fixed, the fixture exits cleanly, and its frame is
now the replay target's content (see the path of a picture above).

## 1. Why this phase exists

*From here on: the plan of 2026-12-11.*

The CPU-side VM can eventually run Wii code, but Wii software does not draw
through a portable API. It writes a GX command stream to the write-gather pipe
and relies on GX's fixed-function vertex, TEV and raster units. Wii U mode does
not expose GX, so those commands must be captured, decoded, and re-expressed as
GX2 draws and shaders.

This is not a wrapper around `libogc`'s GX functions. Games and middleware can
emit GX commands directly, build their own display lists and use GX features
that libogc's convenience API does not cover. The compatibility boundary has to
be the hardware command stream.

The existing `gx2_triangle` program is a toolchain and presentation smoke test,
not a translation layer. It proves that wut, WHBGfx, a GFD shader group and
`.wuhb` packaging work on the target. It does not decode GX, emulate TEV, or
translate guest resources.

## 2. What is already available

### 2.1 GX side

- `libogc/ogc/gx.h` defines the public GX state: eight vertex formats, vertex
  descriptors and attribute formats, eight texture maps, 16 TEV stages, four
  indirect stages, eight lights, matrices, EFB pixel formats and the FIFO API.
- The GX FIFO is a command stream; GX commands are byte-sized opcodes with
  register payloads and primitive commands. The important classes are:
  - `0x00` NOP;
  - `0x08` load CP register (vertex descriptors, VAT, array bases);
  - `0x10` load XF register (matrices, lights, viewport, projection);
  - `0x20`, `0x28`, `0x30`, `0x38` indexed XF loads;
  - `0x40` call display list;
  - `0x44` metrics, one byte (can be ignored/logged);
  - `0x48` invalidate vertex cache, one byte;
  - `0x61` load BP register (TEV, texture, raster, EFB state);
  - `0x80`–`0xbf` primitive commands: bits 6-3 select the primitive type,
    the low three bits select the vertex format (VAT), and a big-endian
    16-bit vertex count follows the opcode byte before the raw vertex bytes.
  This classification is the same one Dolphin's GX opcode decoder uses; see
  the sources at the end of this document.
- The CPU writes GX commands through the write-gather pipe at `0xCC008000`.
  Display lists are guest memory referenced by `0x40` commands. Draw commands
  reference vertex arrays configured through CP registers; vertex data is not
  necessarily copied into the FIFO.
- The guest also writes GX/VI/EFB state through memory-mapped registers and
  performs EFB copies to XFB memory. Those paths need explicit interception;
  they are not part of the FIFO opcode stream.

### 2.2 GX2 side

- wut exposes the Latte/GX2 API in `gx2/*.h`: context state, color and depth
  buffers, textures and samplers, fetch shaders, vertex/pixel shaders,
  uniform registers/blocks, display lists, scan buffers and draw calls.
- GX2 is programmable. There is no TEV or fixed-function vertex pipeline to
  configure. The translator must supply:
  - a fetch shader and attribute streams for the GX vertex format;
  - a vertex shader that reproduces GX transform, lighting and texgen;
  - a pixel shader that reproduces the active TEV stages and fog/alpha rules;
  - GX2 sampler/texture state;
  - GX2 blend, depth, stencil, scissor, viewport and color-buffer state.
- GX2 shader programs are Latte binaries. wut loads GFD containers containing
  shader headers and programs (`gfd.h`, `WHBGfxLoadGFDShaderGroup`). The
  `latte-assembler` tool assembles `.vsh`/`.psh` source into the binary shader
  format used by GFD. There is no GLSL/HLSL compiler in the Wii U runtime.
  (CafeGLSL, linked into the app, now provides one.)
- `GX2InitFetchShaderEx` builds fetch shaders at runtime from
  `GX2AttribStream` descriptions, so vertex layout changes do not require
  offline shader work.
- GX2 has color/depth buffers, scan buffers for TV and GamePad, and
  `GX2CopyColorBufferToScanBuffer`/`GX2SwapScanBuffers` for presentation.
- The core allocation (ADR 0002, core assignment revised by ADR 0007) keeps
  GX2, presentation and the shader cache on the main core 1, with shader
  compilation on a lower-priority thread there. The guest runs on core 2 with
  the single-threaded IOS state machine. With the recompiler the guest moves to
  core 1 and shader compilation to core 2 (ADR 0009).

### 2.3 Repository assets

- `tools/wiiuprogs/gx2_triangle/` — existing WHBGfx/GFD triangle smoke test.
- `gxToGx2/` — the translation layer; [its README](../gxToGx2/README.md) lists
  what it contains.
- `docs/cpu-side.md` — CPU-side assumptions and the Phase 5 hand-off point.
- `docs/decisions/0002-core-allocation.md` — one renderer thread, guest
  snapshots, no live guest pointers in the renderer.

## 3. Design constraints

1. **The guest sees GX, not GX2.** All translation is host-side. Do not require
   guest software to call a new API.
2. **Command-stream fidelity beats API coverage.** Capture and decode the FIFO
   and display lists, not just the subset emitted by libogc.
3. **No live guest pointers in the renderer.** Vertex arrays, index arrays,
   textures, palettes, display lists and uniforms are copied or pinned in a
   snapshot before the renderer consumes them. The guest can overwrite memory at any
   time.
4. **One GX2 owner.** GX2 context, command buffers and shader cache live on the
   renderer core. The guest core never calls GX2.
5. **Correctness before resolution.** First render at the GX EFB resolution
   (640×528), then copy/scale to the host scan buffer. Native 720p/1080p output
   is a later quality feature, not a prerequisite for compatibility.
6. **Fail visibly, not silently.** An unsupported command or shader state should
   produce a log, a diagnostic color or a safe fallback, not corrupt memory or
   hang the guest.
7. **No runtime GLSL compiler assumption.** Shader work is generated offline or
   from a bounded precompiled set; runtime shader compilation is a research
   question, not a dependency. *(Answered: ADR 0004 chose runtime compilation
   with CafeGLSL.)*

## 4. Architecture

The diagram has the cores of ADR 0002. Today GX2 is on core 1, the FIFO is decoded
on core 0 before the hand-over, and finished frames, not commands, cross to the
renderer.

```
guest CPU (core 1)
  ├─ MMIO hook 0xCC008000 / GX FIFO writes
  ├─ CP/XF/BP state shadow
  ├─ display-list reader
  └─ resource snapshotter
          │
          ▼
  SPSC frame packet queue (immutable)
          │
          ▼
GX2 renderer and shader cache (core 2)
  ├─ FIFO/display-list decoder
  ├─ GX state normalization
  ├─ vertex fetch + index conversion
  ├─ shader selection/generation
  ├─ texture upload/cache
  ├─ GX2 draw + render state
  └─ EFB copy / scanout
```

The queue carries **frame packets**, not individual GX2 calls. A packet is a
sequence of normalized commands plus immutable resource snapshots. This keeps
the guest path deterministic and lets the renderer run one frame behind.

### 4.1 Capture point

The first capture implementation hooks the write-gather pipe at
`0xCC008000`. Each accepted 32-bit write is appended to a command buffer. The
parser is stateful because a single GX command can span several writes and
because vertex data and display lists are fetched from guest memory.

The GX FIFO control registers (`CP_FIFO_BASE`, read/write pointers, high
watermark) and the guest's `GX_Init`/`GX_Flush` calls are observed but do not
replace the command hook. The hook is the authoritative ordered stream; FIFO
memory is a transport buffer, not a second source of commands.

Alternative considered: snapshot the FIFO memory at `GX_Flush`. Rejected for
the first implementation because it complicates ordering with display lists and
CPU writes, and because a command can be consumed by the CP before the next
flush.

### 4.2 Display lists

`0x40` carries an address and a size. The decoder reads the display list from
guest memory, recursively decodes it, and applies its commands in order. A
recursion limit and a total-command budget are mandatory; malformed guest data
must not recurse forever or exhaust host memory.

Display-list bytes are copied into the frame packet, or represented by an
immutable snapshot with a stable lifetime. A raw guest pointer is never stored
in a packet consumed by the renderer.

### 4.3 Frame boundary and synchronization

- A guest frame boundary is inferred from EFB copy/VI submission and from
  explicit `GX_DrawDone`/`GX_SetDrawDone`/token commands after those are
  identified.
- The guest core publishes a packet and continues; the renderer consumes
  packets in order.
- Draw-done and token interrupts must eventually be acknowledged to the guest.
  Initially they can be completed at the next safe point; later they become
  fences tied to the renderer's packet completion.
- The queue is bounded. If the renderer falls behind, the guest waits at the
  frame boundary rather than growing memory without limit.

## 5. Translation layers

### 5.1 FIFO and CP state

Decode at least the following CP state before attempting draws:

- vertex descriptor low/high (`VCD_LO`, `VCD_HI`);
- VAT A/B/C for all eight vertex formats;
- array base and array stride for each GX attribute;
- matrix index A/B (position, normal, texture);
- primitive command's VAT and vertex count;
- index stream configuration and primitive restart state, if used.

The normalized form is a `gx_vertex_layout`:

```
struct gx_vertex_layout {
    uint8_t  vat;
    uint8_t  attribute_count;
    struct {
        uint8_t  gx_attr;       /* GX_VA_POS, GX_VA_NRM, ... */
        uint8_t  gx_type;       /* direct/indexed/none */
        uint8_t  gx_components;
        uint8_t  gx_format;     /* u8/u16/f32/... */
        uint8_t  gx_fraction;
        uint32_t guest_base;    /* snapshot key, not a live pointer */
        uint32_t stride;
    } attributes[GX_MAX_VTXATTRFMT];
};
```

The GX attribute order is not the GX2 attribute location order. The translator
assigns stable GX2 locations and builds a `GX2AttribStream[]` with the correct
format, offset, stride and endian mode.

### 5.2 Vertex translation

GX and GX2 vertex stages are not equivalent:

| GX fixed function | GX2 replacement |
|---|---|
| Position matrix + scale | uniform matrix in vertex shader |
| Normal matrix and up to eight lights | uniform arrays + lighting code in vertex shader |
| Texture coordinate generation | vertex shader arithmetic selected by state |
| Two rasterized color channels | vertex shader outputs |
| Fixed-point vertex attributes | `GX2AttribFormat` or conversion to float |
| Quads, strips, fans, points, lines | matching `GX2PrimitiveMode` where possible |
| 16-bit index arrays | `GX2_INDEX_TYPE_U16` or expanded U32 |

Primitive mapping is mostly direct: GX quads map to `GX2_PRIMITIVE_MODE_QUADS`,
triangles/strips/fans and lines/points have direct equivalents. The translator
still has to handle GX-specific winding, culling, and vertex cache invalidation
semantics.

The first vertex milestone should support only `POS` plus a per-vertex color
with a fixed vertex shader and no lighting. Lighting and texgen permutations
come after the draw path is stable.

### 5.3 TEV to pixel shader

TEV is the largest fidelity risk. GX has up to 16 TEV stages; each stage
selects color/alpha inputs, a combiner operation, bias, scale, clamp, compare
mode and destination register. Texture maps, texture coordinates, rasterized
colors, constants and previous-stage values are all inputs.

A TEV stage is conceptually:

```
out = combine(a, b, c, d) * scale + bias
```

with per-channel selectors and special compare modes. GX2 has no TEV, so the
pixel shader must implement the active stage graph.

The plan is to lower TEV to a small shader IR, then to Latte assembly:

- inputs: texture samples, raster color/alpha, constant registers K0–K3,
  previous stage, zero/one/half;
- operations: add, subtract, compare variants, lerp-like combinations;
- per-stage bias, scale, clamp and destination register;
- alpha test and fog as separate pixel-shader epilogues;
- indirect texture stages as a later, explicitly separate feature.

The first pixel-shader milestone should cover one or two stages with a single
texture and a constant color. Multi-stage TEV, compare modes and indirect
texturing follow.

### 5.4 Shader strategy

**Decided differently:** [ADR 0004](decisions/0004-tev-on-latte.md) generates GLSL
for each TEV state and compiles it on the console with CafeGLSL. The options as
seen before that:

1. **Offline shader permutations.** Generate Latte `.vsh`/`.psh` for normalized
   state keys, assemble to GFD/GSH in CI, ship the cache in the app. Predictable
   and fast at runtime, but the state space is large.
2. **Runtime Latte assembler/JIT.** Port or embed an assembler and build shader
   binaries for new state keys on core 2. Flexible, but adds a compiler and a
   large correctness/performance surface.
3. **Uber-shader.** One or a few shaders with dynamic TEV/lighting loops and
   uniform arrays. Small code size, but GPR/instruction/loop limits and
   divergence are unknown.

Recommended path:

- Start with **offline generated permutations for a deliberately small state
  vocabulary**: unlit color, one texture, one texture times vertex color, and
  a two-stage blend for the first fixtures.
- Build a host tool that takes a normalized state key, emits Latte assembly,
  invokes `latte-assembler`, and validates the resulting GFD. Store the
  generated shader and a manifest in the app.
- Measure the number of distinct keys and cache hit rate on the homebrew
  corpus. If permutation count explodes, prototype the uber-shader or a
  runtime assembler on core 2 rather than committing early.
- Always keep a **diagnostic fallback shader** (magenta or flat color) so an
  unsupported key is visible and does not crash the renderer.

Shader keys must include every input that changes generated code, not merely
the current values: vertex format, texgen/lighting enables, TEV stage count and
selectors, texture format family, alpha-test mode, fog mode and relevant
rasterization modes.

### 5.5 Textures, palettes and samplers

GX texture formats and tiling are not GX2 formats and tiling. The first
implementation should decode GX textures on the CPU into a canonical RGBA8 (or
the closest GX2 format), then upload a linear GX2 surface. This is slower but
much easier to validate; direct tiled upload is an optimization after golden
images match.

Formats to cover, in order:

| GX format | First translation |
|---|---|
| I4 / I8 | expand to R8 or RGBA8 |
| IA4 / IA8 | expand to RG8 or RGBA8 |
| RGB565 | `GX2_SURFACE_FORMAT_UNORM_R5_G6_B5` |
| RGB5A3 | `GX2_SURFACE_FORMAT_UNORM_R5_G5_B5_A1` or expand |
| RGBA8 | `GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8` |
| CI4 / CI8 / CI14 | expand palette to RGBA8 |
| CMPR | `GX2_SURFACE_FORMAT_UNORM_BC1` if layout matches, else decode |

The GX texture decoder must handle GX's tiled layout, mip chains, palette
(TLUT) lookup, texture coordinate wrapping and LOD. The first version can
ignore mipmaps for fixtures, but retail software will need them.

Texture cache key:

```
guest address + width + height + format + tiling + mip count + palette address
```

Invalidation comes from `GX_InvalidateTexAll`, texture-region invalidations and
guest writes observed through the memory hook. A conservative first version can
re-decode a texture whenever the guest changes its source range; optimize with
dirty tracking later.

Sampler mapping:

| GX | GX2 |
|---|---|
| clamp / repeat / mirror | `GX2TexClampMode` |
| nearest / linear | `GX2TexXYFilterMode` |
| mip nearest / linear | `GX2TexMipFilterMode` |
| max anisotropy | `GX2TexAnisoRatio` |
| LOD bias/min/max | `GX2InitSamplerLOD` |
| border color | `GX2TexBorderType` / variable border |

### 5.6 Raster, EFB and presentation

GX renders into a fixed 640×528 EFB with a limited set of pixel formats. GX2
renders into ordinary color/depth buffers. The first path should use an
offscreen 640×528 GX2 color buffer and depth buffer, then copy/scale to the
TV and GamePad scan buffers. That preserves GX coordinate and depth behavior
and avoids an immediate resolution-dependent rewrite.

State translation:

| GX | GX2 |
|---|---|
| viewport and scissor | `GX2SetViewport`, `GX2SetScissor` |
| cull mode | polygon control |
| depth test/compare/write | depth-stencil control |
| alpha test | alpha-test registers |
| blend mode/factors | blend-control registers |
| logic op | color control / logic op |
| dither | color control |
| color/alpha update | target channel mask |
| EFB pixel format | color/depth buffer formats and shader output |
| EFB copy | `GX2CopySurface`/`GX2CopyColorBufferToScanBuffer` |
| XFB/VI | scan buffer + swap, not a guest-visible framebuffer |
| TV/GamePad | separate GX2 scan targets |

EFB copies are not just presentation. Some games copy EFB regions into textures
for effects, reflections or resolve passes. The plan therefore separates:

1. **Presentation copy**: EFB color buffer to the TV/GamePad scan buffer.
2. **Texture copy**: EFB region to a GX2 texture that can be sampled later.
3. **XFB emulation**: guest-visible XFB memory used by VI or read back by the
   guest.

The first milestone only needs (1). (2) is required before many retail effects;
(3) is required for games that inspect or re-use XFB data.

GX2's TV and GamePad scan buffers are separate. The initial renderer can draw
the same scene to both, matching `gx2_triangle`; later the GamePad can show a
separate view or be disabled without changing guest semantics.

## 6. Threading and memory model

- **Guest thread** (core 2 with the interpreter, core 1 with the recompiler):
  guest CPU, IOS, FIFO capture and texture decoding. No GX2 calls.
- **GX worker** (core 0): command decoding, display lists and frame building.
- **Main thread** (core 1): GX2 context, command buffer, shader cache, texture
  uploads, draw submission, EFB copies and scanout.
- **Queue:** single-producer/single-consumer frame packets. The producer owns
  the write index; the consumer owns the read index. No locks in the guest
  memory path.
- **Ownership:** a packet owns its command bytes and resource snapshots. The
  renderer never dereferences guest memory. Guest memory is read through the
  VM's accessors while building the packet.
- **Backpressure:** at most two or three packets in flight. The guest waits at
  the frame boundary if the renderer is behind. The implementation must not
  drop frames silently.
- **Allocation:** use fixed-size staging arenas and pooled GX2 resources. Avoid
  malloc/free in the per-draw path; the renderer should reuse command buffers
  and texture storage.

This follows ADR 0002's rules with the cores of ADR 0007, 0009 and 0016.

## 7. Milestones and exit criteria

| Milestone | Deliverable | Exit criterion |
|---|---|---|
| 4A Research | this plan, source notes, fixture list | command classes, format tables and open questions reviewed |
| 4B Capture | MMIO FIFO hook, parser skeleton, command dump | a libogc GX triangle produces a complete, ordered command trace |
| 4C Fixed draw | normalized draw packet, fixed vertex/pixel shader, GX2 triangle | one GX triangle renders on Cemu and Wii U, no guest memory pointers in renderer |
| 4D Vertex formats | VCD/VAT decoder, index conversion, attribute streams | indexed/colored triangle and a transformed quad match reference |
| 4E TEV + texture | one/two-stage TEV, RGBA8/RGB565 texture, sampler | textured quad with correct color and wrapping |
| 4F Raster state | depth, cull, blend, alpha test, scissor | state fixture matrix matches reference |
| 4G EFB/presentation | EFB color/depth, copy to TV/GamePad, XFB path | GX frame is visible on both targets; EFB-copy texture works |
| 4H Shader cache | state-key generation, GFD cache, fallback | repeated frames do not regenerate identical shaders |
| 4I Retail probe | run a small retail/homebrew GX scene | no fatal parser errors; known rendering gaps are logged |

Status: 4A to 4E and 4H are done, 4C and 4E on hardware. 4F lacks culling and
scissor, and 4G lacks the copies on the [graphics list](graphics.md). For 4I, a
WiiWare title runs on the host VM only. Work is now planned with that list, not
with these milestones.

## 8. Test strategy

### Host tests

- **FIFO parser:** synthetic streams for every opcode class, truncated
  commands, oversized display lists, recursion limits and unknown opcodes.
- **VAT decoder:** one test per GX attribute type/format/component combination,
  including fixed-point conversion and normalized values.
- **State normalizer:** deterministic state keys; equal states hash equally;
  irrelevant values do not change keys.
- **Texture decoder:** golden images for I4, I8, IA4, IA8, RGB565, RGB5A3,
  RGBA8, CI4, CI8 and CMPR, including odd sizes and mip levels.
- **TEV lowering:** golden shader IR/assembly for a matrix of stage
  configurations.
- **EFB copy:** coordinate and format tests without a GPU.

### Target tests

- Reuse `tools/wiiuprogs/gx2_triangle` as the presentation baseline.
- Add small GX fixtures built with libogc:
  - `gx_triangle` — position + color, no texture;
  - `gx_textured_quad` — one texture, clamp/repeat;
  - `gx_tev_blend` — two textures or texture × vertex color;
  - `gx_indexed` — 16-bit indices and a non-zero array base;
  - `gx_efb_copy` — render to EFB, copy to texture, draw a quad.
- Run each fixture on Cemu first, then on Wii U. Capture logs, command
  histograms and screenshots.
- Compare against a reference render from Dolphin or a hand-authored expected
  image, allowing for documented filtering and color-space differences.

### Performance tests

- Commands per frame, draws per frame, shader cache misses, texture uploads per
  frame and queue wait time.
- Guest-side capture cost per frame and renderer frame time on Wii U.
- Measure before adding native-resolution output or per-draw synchronization.

## 9. Risks and open questions

### High risk

- **TEV fidelity.** Sixteen stages, compare modes, bias/scale/clamp, indirect
  texturing and alpha bump are a large semantic surface. A generic shader may
  exceed GX2 instruction/GPR limits.
- **Shader permutation explosion.** A state-keyed offline cache may generate
  too many variants. The uber-shader/runtime-assembler decision needs
  measurements, not guesswork.
- **EFB semantics.** Fixed 640×528 resolution, unusual color formats, alpha,
  EFB copies and XFB readback affect both correctness and performance.
- **Texture layout.** GX tiling, palettes and CMPR may not map directly to GX2
  surfaces; CPU decode is the safe first path but may be too slow for retail
  content.

### Medium risk

- Vertex attribute conversion and fixed-point rounding differences.
- GX primitive quirks (quads, winding, culling, vertex cache invalidation).
- GX2 context/thread affinity and command-buffer lifetime.
- TV/GamePad aspect ratio and filtering differences.
- Guest synchronization: draw-done, tokens and VI interrupts.

### Open questions for review

Answered since: 1, WHBGfx; 3, CPU decode; 4, generated shaders per state; 5,
draw done and tokens complete when the command is decoded; 6, the GamePad shows
the same picture as the TV. For 2, frames are drawn at each screen's own
resolution, and only frames with a texture copy use the 640x528 EFB.

1. Should the first renderer use WHBGfx or a custom GX2 context? WHBGfx is fast
   to bring up but hides scan-buffer and context details; a custom context is
   more control and more code.
2. Is a 640×528 EFB target acceptable for the first retail probe, or is
   native-resolution output required earlier for performance/quality tests?
3. Can GX tiled textures be uploaded directly to a GX2 tile mode, or is a CPU
   decode required for correctness? Measure with a texture fixture.
4. What is the first shader strategy after the hardcoded triangle: generated
   permutations or an uber-shader? The answer depends on the distinct state
   count from the homebrew corpus.
5. Which synchronization primitive should back guest draw-done/token waits:
   frame packet completion, a GX2 fence, or a host semaphore?
6. Is GamePad output required for the first playable milestone, or can it show
   a duplicate TV view until later?

## 10. Proposed repository layout

As proposed; there is no `tools/` directory in `gxToGx2/`, and `src/draw/` holds
the frame builder.

```
gxToGx2/
  include/gx/            normalized GX command and state types
  src/capture/           FIFO hook, display-list reader, resource snapshots
  src/decode/            CP/XF/BP decoding and state normalization
  src/shader/            TEV/vertex IR, Latte assembly generation, cache
  src/render/            GX2 context, draw emission, textures, EFB
  tests/                 host parser/format tests and golden data
  tools/                 offline shader generator and fixture runners
```

The host-testable pieces (parser, state normalization, format conversion, shader
IR) should build without wut so they can run in the existing `tools/check.sh`
pipeline. Only `src/render/` and the target fixture applications require the
pinned devkitPro image and Wii U hardware/Cemu.

## 11. Sources and references

- GX public API and limits: devkitPro libogc `ogc/gx.h` (installed in the pinned
  devkitPro image).
- GX command classes: Dolphin `Source/Core/VideoCommon/OpcodeDecoding.h` and
  `OpcodeDecoding.cpp`, which document the FIFO opcode layout and primitive
  encoding.
- GX texture formats and tiling: Dolphin `TextureDecoder_Generic.cpp` and the
  GX format definitions in `ogc/gx.h`.
- GX2 API: wut `include/gx2/*.h`, especially `context.h`, `shaders.h`,
  `texture.h`, `surface.h`, `sampler.h`, `draw.h`, `display.h`, `swap.h` and
  `registers.h`.
- GFD container: wut `include/gfd.h`.
- GX2 smoke test: `tools/wiiuprogs/gx2_triangle/` and devkitPro's
  `wiiu-examples/graphics/gx2/gx2_triangle`.
- GX2 implementation reference: decaf-emu's `src/libdecaf/src/cafe/libraries/gx2`.
- Shader assembly tool: `decaf-emu/latte-assembler` (binary releases used by
  decaf).
- Core/threading decision: `docs/decisions/0002-core-allocation.md`.
