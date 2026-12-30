# 0021: Titles have settings of their own, changed in the menu

Status: accepted. Extends 0017. A title's file was written by the menu and read by
the VM on a Wii U, with the overlay on.

## Context

One settings file for every program (ADR 0017) does not fit: programs want
different controllers, and the first graphics setting, the number of draws a
frame takes, only matters to a few titles. The user asked for a page for each
title, as Swiss has on the GameCube, and for a way to choose debug numbers.

## Decision

- **One file per title, `sd:/wiiu/vm/titles/<name>.ini`, in the format of
  `config.ini`.** The name comes from the path that the VM is given
  (`wii_config_title_id()`), so the menu and the VM agree without telling each
  other.
- **It is read over `config.ini` and holds only what differs from it.** A
  general setting that changes later still reaches every title that did not
  change it. Without a difference there is no file.
- **The menu writes these files and never `config.ini`,** which stays the
  user's. A new file is written beside the old one, then takes its place.
- **The menu's page is made from the list of settings in `cpu/src/config.c`**
  (label, help, value, step). A new setting needs no menu code.
- **The draw limit is a number below a fixed capacity.** Frames have room for
  4096 draws; the limit (2048) is a field of the frame builder. Allocating by
  the setting would save at most 16 MB of the 28 MB that this adds, for one
  more thing that can fail at the start.
- **The debug overlay draws over the finished picture** with the menu's canvas,
  on the thread that presents. Its shader is compiled by the VM's own compile
  thread, so that CafeGLSL is started once.

## Consequences

- Settings apply when a program starts. Changing them while it runs would need
  a menu inside the VM.
- Two apps folders with the same name on different cards share a file, and a
  renamed folder loses its own.
- The overlay reads other threads' counters without a lock. A number can be a
  moment old; none decides anything.
