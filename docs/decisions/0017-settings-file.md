# 0017: Settings are an INI file that people edit

Status: accepted. The file is created and read on a Wii U; the sideways tilt has
not been checked there.

## Context

What the GamePad's buttons do was a table in the code (ADR 0014). With a
Nunchuk and a remote held sideways there is no single right table any more:
programs differ, and so do players. The user asked for a simple file that can
be edited by hand, and for the D-pad's orientation and the use of each stick to
be settings.

## Decision

- **One INI file, `sd:/wiiu/vm/config.ini`**, beside the NAND and the shader
  store. INI needs no quoting and no indentation, so there is little to get
  wrong, and a parser for it is small enough to write here. YAML would need a
  library; a `config.h` would need a rebuild.
- **The defaults are in the code**, and the file only changes them. When there
  is no file, Tucuxi VM writes one from the defaults, with comments. A file
  that exists is never written to.
- **Mistakes do not stop anything.** Each one becomes a warning with its line
  number in `sd:/vm_test.txt`, and that setting keeps its value.
- **Parsing and mapping are portable** (`cpu/src/config.c`,
  `cpu/src/pad_map.c`) and tested on the host. `lib/source/config.c` finds the
  file; `lib/source/wpad.c` reads the GamePad and applies the mapping.
- **`sideways` turns what the player does, not what a key names.** The D-pad, a
  stick used as one and the acceleration are turned. A button set to `up`
  presses the remote's up.
- **The Nunchuk is plugged in when something is mapped to it**, so there is no
  separate setting that could disagree.

## Consequences

- vm_test reads the file, however it was started. The launcher does not need
  it.
- An unknown section is skipped with one warning, so a later version can add
  sections, for example for one program, and an older one still reads the rest.
- By default every program now sees a Nunchuk while the GamePad is the remote.
  A program that wants a remote alone needs a changed file until there are
  settings for each program.
- The GamePad has one accelerometer, which is the remote's. The Nunchuk's
  reports that it lies still.
