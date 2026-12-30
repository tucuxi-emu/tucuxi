# Graphics list

The parts of the Wii's graphics chip (GX) that Tucuxi does not draw yet, and
what 0.5.0 was measured against (see the [roadmap](roadmap.md#release-plan)).

**0.5.0 needed at least 15 of these 20 Done, and a correct picture in Neverball,
SuperTux Wii and ClassiCube on a retail Wii U.** Both are met: 16 are Done, and
the three programs, judged on the picture and not on speed, look right.

## States

| State | Meaning |
|---|---|
| Done | A test program shows the expected picture on a Wii U, and the part has host tests |
| Written | The code exists but is off, or has not been checked on a Wii U |
| Missing | Ignored, or drawn as something simpler |

## The list

"Seen in" comes from the [count below](#which-programs-use-them). Dithering is not
done either. It is not counted: it only smooths colours in the 6-bit framebuffer
formats, which are drawn with 8 bits (feature 15).

| # | Feature | State | What happens now | Seen in |
|---|---|---|---|---|
| | **Shapes and colour** | | | |
| 1 | Culling (hiding the backs of shapes) | Done | Hidden sides are not drawn; `gx_cull` showed the expected picture (2026-12-26) | Neverball |
| 2 | Colour from a register instead of the vertex | Done | Drawn; `gx_light` showed the expected picture (2026-12-26) | Neverball |
| 3 | Lighting: 8 lights, ambient, falloff, spotlights | Done | Lit per vertex; as above | Neverball |
| 4 | Second colour channel | Done | As above | Neverball |
| 5 | Line and point sizes | Done | Drawn with their size; `gx_scissor` showed the expected picture (2026-12-26). A texture on a wide line or a point is not spread over it | Neverball |
| | **Textures** | | | |
| 6 | The program's own smaller versions of a texture (mipmaps) | Done | Used by distance; `gx_mipmap` showed the expected picture (2026-12-26) | Neverball |
| 7 | LOD bias and anisotropic filtering | Done | As feature 6. The choice between edge and diagonal LOD is ignored | - |
| 8 | Texture coordinates from lights and colours (emboss, toon shading) | Missing | A constant | - |
| 9 | Indirect textures (water, heat haze) | Missing | Ignored | - |
| | **Pixels** | | | |
| 10 | Scissor box and offset | Done | Cut off and moved; as feature 5 | 240p Test Suite, Wii-Tac-Toe |
| 11 | Logic operations | Done | Drawn; `gx_pixel` showed the expected picture (2026-12-26) | - |
| 12 | Fog | Done | Drawn, with range adjustment; as feature 11 | - |
| 13 | Depth from a texture (Z textures) | Done | Used for the depth test and fog; as feature 11. Not known: the byte order of 16-bit ones | Neverball |
| 14 | Fixed destination alpha | Done | Stored, with a second pass where the colour is blended by alpha; as feature 11 | - |
| 15 | Framebuffer formats without alpha, or with less colour | Done | Without alpha it reads as 1; as feature 11. Colours keep 8 bits on purpose | - |
| | **Copies of the picture** | | | |
| 16 | Half-size copies | Done | Made; `gx_copies` showed the expected picture (2026-12-26) | ASCII Odyssey |
| 17 | Greyscale (intensity) copies | Done | As feature 16 | - |
| 18 | Depth copies (shadows) | Done | As feature 16 | - |
| 19 | Copies written to guest memory | Missing | Usable as textures only; the program cannot read them | - |
| 20 | Reading and writing single pixels (EFB peek and poke) | Missing | Not modelled | - |

## Order of work

1. **Culling** (1). Done.
2. **Colour and lighting** (2, 3, 4): done, and **sizes** (5) too. These change the
   code that handles every vertex, which is also the largest
   [slow spot for 3D](performance.md#3d-shapes): do the direct vertex loops
   and the once-per-draw matrices in the same work. ClassiCube needs that
   most.
3. **Scissor** (10): done. **Mipmaps** (6, with 7): done.
4. **Copies** (16, 17, 18): done. The
   [texture slow spots](performance.md#textures) next to them are still open.
5. **Pixel shader features**: 11 to 15 are done, 9 is missing. No listed program was
   seen to use most of them, but retail games do.

`dropped_draws` in `vm_test.txt` counts the shapes lost, for example because a
frame is full, so that they are not mistaken for a missing feature.

SuperTux Wii reaches its title screen on the host VM since the trap instructions
follow their condition. On a Wii U it was played for ten minutes on 2026-12-27:
levels, map and text look right and no draw was dropped. It holds full speed in
its levels and drops to about 58% for some stretches.

Neverball ran on a Wii U at 9 to 11% of a Wii's speed. Its ball was missing on
2026-12-26: its threads shared floating-point registers, because the FP
unavailable exception was never raised. With that fixed, the levels played on
2026-12-27 look right, and none of the 444 copies it makes for its shiny
floors failed. Such a floor has not been looked at itself.

## How each part is tested

- Host tests for the decoded state and the values or shader made from it.
- A small program in `tools/wiiprogs/` that draws the feature beside a plain
  shape, so that a wrong result is easy to see. Related features can share a
  program. The expected picture is recorded in
  [hardware testing](hardware-testing.md).
- A run on a Wii U. Only that makes a part Done.

## Which programs use them

Counted on 2026-12-22 by running 14 programs on the host VM with the network
off, for up to 75 seconds each and with A pressed four times. For each draw a
temporary build looked at the GX registers. A run this short does not reach
every screen, so "-" means "not seen", not "not used".

- **Neverball** uses most: 98% of its draws are culled, 94% use mipmaps, and
  20% are lit, which hold 85% of its vertices.
- **ASCII Odyssey** makes a half-size copy in every frame.
- **240p Test Suite** and **Wii-Tac-Toe** set a scissor box smaller than the
  picture. Both looked right on a Wii U without it.
- **CavEX**, no longer on the homebrew list, uses culling and scissor.
- **BounceWii, Terri-Fried, OpenHCL, Flapwii Bird, Wii Static, Tetwiis and
  GRRLIB Examples** used none of the 20 as far as they ran.
- **SuperTux Wii** stopped after five draws, and **ClassiCube** drew nothing
  with GX because the test copy lacks its downloaded resources. Neither is
  measured.

No draw was dropped in any of these runs. The most draws in one frame were
about 250 in Neverball. A frame takes 2048 unless `draw_limit` says otherwise
(`docs/configuration.md`).
