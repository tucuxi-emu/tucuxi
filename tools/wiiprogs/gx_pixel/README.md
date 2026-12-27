# gx_pixel — what happens to a pixel after its colour is known

A Wii executable that draws logic operations, fog, depth from a texture, a fixed
alpha and a framebuffer without alpha, and exits with `sc`.

## Expected picture

Five rows of small pictures on dark grey. Each is drawn twice: with the effect, and
right below it the same from plain colours. **The upper and the lower half of each
must look the same.**

| Row | From left to right |
|---|---|
| 1 and 2 | the sixteen logic operations, `GX_LO_CLEAR` to `GX_LO_SET` |
| 3, fog | linear; exponential; squared; reverse; reverse squared; linear without perspective; a wall that goes away; more fog to the right (range adjustment) |
| 4, depth | 24 bits; 8 bits; added to the shape's own; tested too early to count (all red); kept for the next shape (red, green); as the depth for fog |
| 5, alpha | a fixed alpha; a colour blended while it is stored, and that alpha; the same blended with the alpha that was there; then without an alpha channel: all of the colour, none of it, and its alpha (white) |

Rows 1 and 2 have a left and a right half of their own, and so do four of row 4 and
the second and fourth of row 5. The last two places of row 4 are empty.

The fog's plain colours are worked out by the program from the formulas; the rest
follow the SDK's descriptions. The program has not been run on a Wii.

16-bit depth textures are not here: Dolphin reads their two bytes the other way
round from how it copies them, so which is right is not known.

## Build

```sh
./build.sh
```

Outputs `gx_pixel.dol` and `.elf` in this directory.

## Host check

```sh
WII_GX_DUMP=1 ../../../cpu/build/run_guest gx_pixel.dol 60000000
```

Expected: `halt: sc` after about 990,000 instructions, `gx copies=4 dropped=0` and
`made=1` for copies 0 to 2. The host makes no pictures.

## On a Wii U

Copy the `.dol` to `sd:/wiiu/vm/test.dol` and open Tucuxi VM itself, not the menu,
so that the picture stays. It matched on 2026-12-26
([picture](../../../docs/hardware-testing.md)).
