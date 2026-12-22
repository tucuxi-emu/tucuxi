# 0014: The GamePad's touchscreen is the Wii Remote's pointer

Status: accepted. Touch and tilt were tried on a Wii U with `wpad_test`. The
buttons below are now defaults that a settings file can change, and the sticks
are in use (ADR 0017).

## Context

A real Wii Remote connected to the Wii U is passed through: its buttons,
acceleration and infrared dots go to the guest's remote. The GamePad has to
stand in for a remote when there is none. It has the buttons, an
accelerometer and a gyroscope, but no infrared camera, and many programs
cannot be used without the pointer.

## Decision

- **Touch is the pointer.** Touching the guest's picture points the remote at
  that place. The user proposed this.
- **The pointer stays when the finger lifts**, so that a button can follow.
  Touching beside the picture points the remote away from the screen, which
  some programs need.
- **R is also A, and ZR is also B**, to press them while a thumb is on the
  screen. L, ZL and the sticks are left for the Nunchuk.
- **A touch does not press A.** Programs that aim and press separately would
  misread it.
- **Tilt is passed through**, as if the remote lay on the GamePad's screen
  and pointed away from the player.
- **The guest gets infrared dots, not a pointer.** Its own library works the
  pointer out, as on a Wii. `wii_wpad_set_pointer()` places a sensor bar's
  two ends where the camera would see them, turned by the remote's roll, for
  a 4:3 screen with the bar above it (the SYSCONF Tucuxi writes).

## Consequences

- The dots are placed for libogc. On the host VM `wpad_test` puts the pointer
  within 9 pixels of the target on a 640x480 screen, also when tilted by 60
  degrees. The SDK's KPAD library scales the pointer in its own way and has
  not been measured.
- The guest can only see a gyroscope through a Wii MotionPlus, which the
  virtual remote does not have yet.
- One source drives a slot: a real remote on channel 0 replaces the GamePad.
  Mixing the two is still open.
