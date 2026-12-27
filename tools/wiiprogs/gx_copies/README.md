# gx_copies — copies of the picture that convert it

A Wii executable that copies one small picture of the EFB in fifteen ways: at half
size, in greyscale, one channel at a time, and its depth. It then shows them and
exits with `sc`.

## Expected picture

Fifteen pictures of four squares, in three rows of five, on dark grey. Each is
drawn twice: the copy, and right below it the same from plain colours. **The upper
and the lower half of each must look the same.**

| Row | From left to right |
|---|---|
| Top | half size (red, green, blue, white); lines at half size (an even grey); `I4`; `I8`; the alpha of `IA8` at half size |
| Middle | `R8`; the alpha of `RA4`; `A8`; the alpha of `GB8`; `YUVA8` as colours |
| Bottom, depth | `Z8`; `Z8M`; the alpha of `Z16`; the alpha of `Z16L`; `Z24X8` as colours, at half size |

What each copy should hold follows Dolphin's texture conversion shaders. The program
has not been run on a Wii.

## Build

```sh
./build.sh
```

Outputs `gx_copies.dol` and `.elf` in this directory.

## Host check

```sh
WII_GX_DUMP=1 ../../../cpu/build/run_guest gx_copies.dol 20000000
```

Expected: `halt: sc` after about 1,030,000 instructions, `gx copies=16 dropped=0`,
and `made=1` for copies 0 to 14. The last is the copy to the screen. The host makes
no pictures, so what is in the copies shows only on a Wii U.

## On a Wii U

Copy the `.dol` to `sd:/wiiu/vm/test.dol` and open Tucuxi VM itself, not the menu,
so that the picture stays. `vm_test.txt` should have `copy_shader=1`,
`efb_copies=15` and `efb_failed=0`. It matched on 2026-12-26
([picture](../../../docs/hardware-testing.md)).
