# Settings

Tucuxi reads its settings from one text file on the Wii U's SD card:

```
sd:/wiiu/vm/config.ini
```

Tucuxi VM writes this file, with every setting at its default, the first time
it starts and finds none. Edit it with any text editor and save it as plain
text (UTF-8). It is read each time a program starts, so a change needs no
reinstall. Tucuxi never changes a file that is already there. To get the
defaults back, delete it.

At present the settings are about one thing: what the GamePad's buttons and
sticks do while it stands in for a Wii Remote. Real Wii Remotes are not
affected.

## How to write it

- One `key = value` on each line, below `[gamepad]`.
- `;` and `#` start a comment, on a line of their own or after a value.
- Capital letters, spaces around names and blank lines do not matter.
- A key you leave out has its default. If a key is there twice, the last
  valid value counts.

A mistake never stops Tucuxi. The setting keeps its default (or the last valid
value above it), and `sd:/vm_test.txt`, written when the program ends, names
the line:

```
config file=loaded warnings=1
config gamepad orientation=upright left_stick=nunchuk ...
config warning line 14: 'C' is not a value for a
```

`file=` is `loaded`, `created` (there was no file; there is one now),
`missing-and-not-written` or `unreadable`. In the last two cases the defaults
are used.

## The `[gamepad]` section

| Key | Default | Values |
|---|---|---|
| `orientation` | `upright` | `upright`, `sideways` |
| `left_stick` | `nunchuk` | `nunchuk`, `dpad`, `none` |
| `right_stick` | `dpad` | `nunchuk`, `dpad`, `none` |
| `a` | `A` | a button, see below |
| `b` | `B` | a button |
| `x` | `1` | a button |
| `y` | `2` | a button |
| `l` | `nunchuk_c` | a button |
| `r` | `A` | a button |
| `zl` | `nunchuk_z` | a button |
| `zr` | `B` | a button |
| `plus` | `plus` | a button |
| `minus` | `minus` | a button |
| `tv` | `home` | a button |
| `left_stick_click` | `none` | a button |
| `right_stick_click` | `none` | a button |

A button is one of `A`, `B`, `1`, `2`, `plus`, `minus`, `home`, `up`, `down`,
`left`, `right`, `nunchuk_c`, `nunchuk_z` or `none`.

Three things on the GamePad have no key. Its D-pad is always the Wii Remote's
D-pad, its touchscreen is always the pointer, and its HOME button belongs to
the Wii U. Most programs exit with the Wii Remote's HOME, so keep `home` on
some button.

With a real Wii Remote connected, the program sees that remote instead of the
GamePad, with one exception. The remote's HOME button opens the Wii U's HOME
Menu, so the GamePad's button for `home` (TV) still works.

`tv = home` works a little differently from the other buttons. HOME is sent
when you let go of TV, as a short press. If you hold TV with another button or
the D-pad, the program gets neither, so that button combinations of Aroma
plugins, such as TV and left for a screenshot, do not reach it. With `tv` set
to anything else, it acts at once, and combinations reach the program.

### Orientation

`upright` is a Wii Remote that points at the TV. `sideways` is one held like a
NES controller, with its front end to your left; many 2D games want that.

With `sideways`, the D-pad and the tilt are turned, so that you press and tilt
the way you see it:

| You press | The Wii gets |
|---|---|
| left | up |
| right | down |
| up | right |
| down | left |

This is also true for a stick set to `dpad`. It is **not** true for a button
set to a direction: `x = up` always presses the Wii Remote's own up.

### Sticks

- `nunchuk` moves the Nunchuk's stick. If both sticks are set to it, the one
  you push further counts.
- `dpad` presses the D-pad, with diagonals, when the stick is about half way
  out. It works together with the real D-pad. Opposite directions at the same
  time cancel each other out.

### When the Wii sees a Nunchuk

A Nunchuk is plugged in when a stick is set to `nunchuk`, or a button to
`nunchuk_c` or `nunchuk_z`. By default that is the case. Some programs change
their controls when they see one, or want a Wii Remote alone. For those, set
all of these keys to something else, as in the example. The Nunchuk's own
motion sensor always reports that it lies still.

## Example: a sideways Wii Remote without a Nunchuk

```ini
[gamepad]
orientation = sideways
left_stick = dpad
right_stick = none
l = none
zl = none
; 1 and 2 under the right thumb
b = 1
a = 2
x = A
y = B
```

## Permissions on the Wii's SD card

A second file says which folders of the Wii's SD card (`sd:/wiiu/vm/sd`) each
program may see and change:

```
sd:/wiiu/vm/permissions.yaml
```

It is written the first time a program is started from the menu, and is never
changed after that. A program it does not list sees its own folder in `apps`
and everything outside `apps`, and may change both. Other programs' folders are
hidden from it.

```yaml
neverball:              # its folder in apps; Default is for all programs
  music: ReadOnly       # a folder of the card
  apps:
    Root: None          # loose files, and folders not named here
    neverball: ReadWrite
    neverputt: ReadOnly
```

- `Root` right below the program stands for the card itself.
- Indent with spaces, not tabs. Folders go no deeper than in the example.
- Capital letters do not matter. The most exact line counts, and a program's
  own lines come before those of `Default`.
- To let a program see every other program, as LibreShop and the file manager
  do, give it `apps: ReadWrite`.

| Permission | The program can |
|---|---|
| `ReadWrite` | see and change files |
| `ReadOnly` | see files |
| `WriteOnly` | add files; those already there are hidden and are not replaced |
| `None` | neither; the folder is hidden |

A program is not told when a change is not allowed. It sees its change until it
ends; then the change is dropped. If a program's settings are gone the next
time, look in `sd:/sd_changes.txt`, which lists what the last run changed:

```
wrote            apps/neverball/.neverball-dev/neverballrc
rejected         apps/other/save.dat
kept             apps/neverball/old.dat
written=1 dirs=0 removed=0 rejected=1 kept=1 failures=0
```

`kept` is a file the program deleted. It is kept because something else was
rejected in the same run, and it could be the only copy left.

Mistakes in this file are named in `sd:/vm_start.log`, and those lines are left
out.
