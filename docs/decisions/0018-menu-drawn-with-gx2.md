# 0018: The menu is drawn with GX2, from code that also runs on the host

Status: accepted; runs on a Wii U (2026-12-23). Supersedes the parts of ADR 0008
and ADR 0013 that have the launcher draw text with OSScreen and never touch
GX2.

## Context

The launcher drew plain text with OSScreen. That was enough to prove the
hand-off to `vm_test` (ADR 0013), but it shows no icons, looks like a debug
tool, and Aroma's screenshot plugin cannot capture it. The user asked for a
graphical menu in the spirit of the Homebrew Channel.

OSScreen caused crashes when it shared a process with GX2 and when it was used
after ProcUI had released the foreground. ADR 0013 already moved the VM's GX2
use to another process, so the launcher can use GX2 alone.

The choices for drawing were:

- **Software into a buffer that GX2 shows.** No shader, but a 1080p picture is
  8 MB, and redrawing moving water, text and the GamePad's picture every frame
  is more than one core can be relied on to do 60 times a second.
- **SDL2**, which the build image has. It takes over ProcUI and the foreground,
  the part of this program that was hardest to get right.
- **GX2 triangles through WHBGfx**, as `vm_test` draws.

## Decision

- **GX2 through WHBGfx, with one shader pair** (a texture times the vertex
  colour), compiled at start by CafeGLSL, which `vm_test` already relies on.
  The build image has no offline shader compiler. Compiling takes an estimated
  0.2 s from the times in ADR 0004.
- **A portable canvas between the menu and GX2** (`vm/canvas.h` in `lib/`).
  The menu describes shapes, images and text in a 1280x720 picture; the canvas
  makes triangles in each screen's pixels. The same triangles are drawn by GX2
  on the console and by a small software renderer in the host preview.
- **The menu's logic is portable too** (`menu.c`): selection, scrolling,
  repeat, touch and layout have no Wii U call and are tested on the host.
- **Text uses the console's shared font**, drawn by FreeType into a glyph
  texture as it is needed. Tucuxi then ships no font. Widths come from the
  font's own units, so text is cut and wrapped alike on both screens.
- **Icons are read by a thread on core 0**, one at a time, those on the screen
  first, and are decoded by libpng with limits on the file and the picture.
- **A opens the details and A again starts**, as in the Homebrew Channel, with
  the cursor already on Start. `+` starts from the list for those who know what
  they want.

## Consequences

- The launcher grows from about 100 KB to 3.7 MB, most of it CafeGLSL, and it
  is loaded again after every program. If that proves slow, a precompiled
  shader would remove it.
- If the shader or the font cannot be set up, the launcher logs why to
  `sd:/launcher.log` and ends. There is no text fallback.
- Everything the menu draws with is in MEM2. Only WHBGfx's buffers are in MEM1
  and the foreground heap, and WHBGfx gives them back and takes them again
  around the HOME Menu. The menu draws nothing while it is not in the
  foreground, and makes no GX2 call of its own when it exits.
- The preview uses another font than the console, so small differences in text
  width are to be expected.
