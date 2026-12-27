# ADR 0010 — EFB copies: one offscreen EFB, texture aliases and presentation

Date: 2026-12-17
Status: accepted (2026-12-17); both screens are drawn directly for now (see
"Update 2026-12-21")

## Context

GX renders into a fixed 640x528 embedded framebuffer (EFB). Programs copy
regions of it with BP 0x52: either to the external framebuffer (XFB) for
display, or to a texture in guest memory for a later draw. Both use the same
source rectangle (0x49, 0x4A), destination address and stride (0x4B, 0x4D),
format and flags (0x52), and clear colour (0x4F-0x51). The copy can clear the
EFB afterwards, scale vertically or by half, and convert to a GX texture
format.

Today `wii_gpu` uses a copy-to-XFB as a frame boundary, and the GX2 renderer
draws each frame directly into the TV and GamePad scan buffers, pillarboxed
4:3. Copy parameters are captured in `gx_frame.copies` but the renderer
ignores them. That works for simple programs and cannot express either copy
destination.

Two constraints shape the solution:

- GX geometry, viewport, scissor and depth are defined against a 640x528 EFB,
  not against a 1280x720 scan buffer. Drawing straight into the scan buffer
  bakes the final resolution into every coordinate decision.
- A texture copy must be sampleable by subsequent draws in the same frame,
  before the guest sees an XFB or the frame ends.

## Options

### A. Keep drawing into the scan buffer; interpret copies as presentation hints

Use the copy source rectangle to set the presentation viewport and scissor,
and ignore texture copies for now.

- For: small; no new render target; keeps the current frame handoff.
- Against: cannot implement texture copies at all; copy scaling and clear
  semantics are approximated; a later real EFB target would invalidate the
  presentation math again.

### B. One offscreen EFB, copies as GX2 surfaces

Allocate a 640x528 RGBA8 colour buffer and matching depth buffer. Draw every
frame into them with the EFB viewport. At a copy:

- **to texture**: copy the requested region into a GX2 texture whose guest
  destination address is recorded; later draws that bind that address sample
  the copy instead of decoding guest memory;
- **to XFB**: present the requested region on the TV and GamePad scan buffers,
  with the source rectangle and vertical scale applied.

- For: matches GX's coordinate and depth model; both copy types share one
  source; texture copies are visible to later draws in the same frame; copy
  clear is a normal GX2 clear; the EFB can later become the readback source
  for guest-visible XFB memory.
- Against: an extra full-size render pass and a blit to each scan buffer; the
  renderer must track texture aliases by guest address; unusual EFB pixel
  formats need conversion.

### C. Render at scan-buffer resolution and fake the EFB copies

Scale all geometry up to 1280x720 and scale copy rectangles back down.

- Against: breaks GX's fixed viewport, scissor, depth precision and copy
  alignment; two different resolutions produce different rasterization. Not
  acceptable for compatibility.

## Decision

Take **B**, in stages:

1. **Capture (done in this change):** `gx_bp_efb_copy()` decodes BP 0x49-0x52;
   `gx_frame.copies` records each copy with the draw index it followed, so a
   renderer can replay draws and copies in order. `gx_efb_copy` emits one
   texture copy and one display copy.
2. **Offscreen EFB:** `gx2_renderer` owns 640x528 colour and depth buffers.
   Draws set the EFB viewport; presentation copies the region named by the
   last XFB copy to each scan buffer. **Implemented for the TV** with
   `GX2CopyColorBufferToScanBuffer()`; the GamePad keeps the direct target
   path because the EFB-sized copy is not accepted there yet.
3. **Texture copies:** on a copy-to-texture, copy the source rectangle into a
   GX2 texture and store `(guest address -> GX2Texture)` in the renderer.
   `bind_textures()` checks that alias table before decoding guest memory.
   The first version may support only RGBA8 destinations and a 1:1 copy;
   formats, half-scale and vertical scale follow.
4. **Guest-visible XFB:** once presentation is stable, read the EFB copy back
   into guest XFB memory for programs (and VI) that inspect it.

The guest-side capture stays authoritative: the renderer never reads guest
memory to discover a copy.

## Update 2026-12-21

`GX2CopyColorBufferToScanBuffer()` can neither crop nor keep a shape: on a 16:9
TV it stretched all 640x528 pixels over the screen, unused lines included. A
4:3 CRT had hidden the stretching. Until there is a shader blit, both screens
are drawn directly, with the region of the last XFB copy placed by
`gx_screen_place()`. The offscreen EFB stays for step 3
(`gx2_renderer_draw_efb()`, since replaced), which does not depend on how the picture is
presented.

## Update 2026-12-22

Step 3 is implemented for colour copies at full size to RGB565, RGB5A3 and
RGBA8:

- Aliases outlive their frame: Wii-Tac-Toe copies once and samples from then
  on. The guest's side keeps the list (`gx/efb_textures.h`) and drops an alias
  when a digest of guest memory at the address changes, so no write tracking
  is needed. Guest memory itself is still not written.
- A copy is made once, so its frame waits until its shaders are compiled, and
  a frame with a copy is joined to the next instead of being dropped
  (`gx_frame_append()`).
- The off-screen EFB is only drawn for frames with a texture copy. When a frame
  begins with a copy, the picture is in the frame before, which is then drawn
  there first.

Half-size, intensity and depth copies still sample guest memory.

## Consequences

- The renderer gains a fixed-size render target, a depth buffer and a blit
  path; its current direct-to-scan draw becomes a presentation step.
- (As planned; the update of 2026-12-22 has what was built.) Texture aliases are
  per frame and keyed by destination address; a later
  guest write to the same address must invalidate the alias (the existing
  texture cache invalidation can be reused).
- The frame packet keeps copies out of its wire format for now; `gx2_replay`
  continues to read version 3. A later packet version may serialize copies
  for offline replay.
- Hardware verification needs a fixture that samples the texture copy in the
  same frame; `gx_efb_copy` is the source for that fixture's next revision.

## Open questions

- Whether `GX2CopySurface` can scale directly on Latte, or whether the first
  presentation path needs a shader blit.
- How to map GX EFB copy formats (RGBA8, RGB565, RGB5A3, ...) to GX2 surface
  formats without a CPU decode.
- Whether an EFB region copied to a texture should also remain readable from
  guest memory, or whether only the renderer's alias is needed first.

## Update 2026-12-26

Half-size, intensity, single-channel and depth copies are made too. They need the
pixels changed, which `GX2CopySurfaceEx()` cannot do, so the EFB is drawn into the
copy's texture with one shader (`gx/copy_glsl.h`). A uniform block says which
channels or depth bytes go where, so a new kind of copy compiles nothing. Plain
copies still use `GX2CopySurfaceEx()`.

- The off-screen depth buffer is now `FLOAT_R32`, which holds all of GX's 24 bits
  and can be sampled.
- RGB565 and RGB5A3 keep 8 bits per channel. The 4-bit formats lose their low bits
  as on a Wii.
- A frame holds 24 copies instead of 8.

Known differences: the vertical copy filter and gamma are ignored, and a copy that
clears the EFB clears all of it, not only the rectangle it copied. Guest memory is
still not written.
