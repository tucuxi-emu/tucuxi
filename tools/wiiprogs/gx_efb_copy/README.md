# gx_efb_copy — EFB copies to a texture and to the XFB

A Wii executable that draws through libogc GX, copies a 64x64 region of the
EFB into a texture, draws again, then copies the full 640x528 EFB to an
external framebuffer and exits with `sc`. It exercises the BP copy registers
(0x49-0x52) in the order a render-to-texture program uses them:

1. draw a triangle;
2. `GX_SetTexCopySrc(16, 16, 64, 64)` and `GX_SetTexCopyDst(64, 64,
   GX_TF_RGBA8, GX_FALSE)`, then `GX_CopyTex(s_texture, GX_TRUE)` — this does
   not end the frame;
3. draw the triangle again;
4. `GX_SetDispCopySrc(0, 0, 640, 528)` and `GX_SetDispCopyDst(640, 528)`,
   then `GX_CopyDisp(s_xfb, GX_FALSE)` — this ends the frame.

The copy destinations point at scratch buffers, so the fixture needs no
VIDEO setup. `GX_SetCopyClear` sets a blue clear colour with maximum depth.

## Build

```sh
./build.sh
```

Outputs `gx_efb_copy.dol` and `.elf` in this directory.

## Host check

```sh
../../../cpu/build/run_guest gx_efb_copy.dol 20000000
```

Expected: `halt: sc`, `gx frame completed=1`, `gx copies=2 dropped=0`, and:

- copy 0: `draw=1 src=16,16 64x64 dest=… xfb=0 clear=1` (texture copy);
- copy 1: `draw=2 src=0,0 640x528 dest=… xfb=1 clear=0` (display copy).

The destination addresses are the guest addresses of `s_texture` and `s_xfb`
(check `llvm-nm` on the `.elf`). `gx tlut loads=0 copied=0 failed=0`.

## On a Wii U

The renderer supports full-size colour copies like this one since 2026-12-22
([ADR 0010](../../../docs/decisions/0010-efb-copies.md)): it draws the frame off the
screen and keeps the copied part as a texture. This fixture never samples its copy,
so on screen it shows only that the frame still completes; Wii-Tac-Toe is the
program that has checked the result on a console.
