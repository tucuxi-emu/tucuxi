# From 480i to your TV

A Wii program usually asks for 480i. Tucuxi shows its picture as whole frames
of 480 lines (480p), scaled to the resolution the Wii U draws at. This page says
how, why, and what differs from a Wii.

## What a Wii does

In 480i the TV gets 60 *fields* a second, not frames: first lines 0, 2, 4 and so
on, then lines 1, 3, 5. Two fields make one picture of 480 lines. In 480p every
one of the 60 pictures has all 480 lines.

The program does not draw in fields. Most draw a whole frame of up to 480 lines,
copy it to the *external framebuffer* (XFB) in memory, and the Wii's video
interface (VI) picks the lines of each field out of it. The interlacing is the
last step, made for the TV.

## What Tucuxi does

Programs see a Wii that is set to interlaced video (`IPL.PGS` is 0), so most
choose 480i. The VI still counts fields and raises its interrupt for each, about
60 a second for NTSC, so programs keep their speed. Only the last step differs:

- **Graphics (GX) programs:** the picture is not read back from the XFB. The
  Wii U's GPU draws the program's shapes itself, at the size of each screen, so
  edges are sharper than on a Wii. A program that also uses its picture as a
  texture is drawn at the Wii's own 640x528 and then scaled.
- **Text and programs that write the XFB themselves:** `wii_vi_convert()` takes
  line 0 from the top field, line 1 from the bottom field, and so on (*weave*).
  The result is all 480 lines at once, scaled by a whole number where it fits.

The Wii U draws at 480p, 720p or 1080p, after the TV resolution in its System
Settings. The GamePad always gets 854x480.

## Why

- The whole frame is already there. Sending half its lines at a time would
  throw away detail, and flicker on thin lines, to suit old TVs.
- Modern TVs are progressive: one that gets 480i has to put the frame together
  again, which costs time and often quality.
- One path serves programs that ask for 480i and for 480p.

## What differs from a Wii

- **No deflicker filter.** Many programs ask the GPU to blend neighbouring lines
  when it copies a frame to the XFB, so that thin lines do not flicker in 480i.
  Tucuxi skips this: there is no flicker to hide, and the picture is sharper.
- **Combing.** A program that writes the XFB itself and changes it between two
  fields can show two moments in alternate lines.
- **Field rendering.** A program that draws each field separately, at half the
  height, gets no special treatment. We know of none to try it with.

The code is in `cpu/src/vi.c` (`wii_vi_picture_get()`, `wii_vi_convert()`,
`wii_vi_fit()`) and `lib/source/display.c`.
