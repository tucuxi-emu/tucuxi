# 0019: Each program sees its own part of the SD card

Status: accepted

## Context

All homebrew shares one folder, `sd:/wiiu/vm/sd` (ADR 0012). Every program can
see and change every other program's files, and the VM lists all of them before
it starts one: with 2,800 files that took 22 s on a Wii U, most of it for
programs that were not running (the listing itself has been made faster since).

Options:

1. **A folder (card) for each program**, with files that several use kept once
   in a base folder. Installing a program, or sharing a save, then means knowing
   which card a file belongs to. Hashing two installed programs (1,895 files,
   141 MB) found no file in both.
2. **A disk image** such as qcow2, with snapshots and copy on write. Files could
   no longer be copied in over FTP.
3. **One folder, and a view of it for each program.**

## Decision

Option 3, chosen by the user, with the rules in a file they can edit:
`sd:/wiiu/vm/permissions.yaml` (`wii/sd_rules.h`; guide:
[configuration.md](../configuration.md#permissions-on-the-wiis-sd-card)).

- **Form.** Program, folder, subfolder: three levels at most, so that a small
  parser of our own is enough. `ReadOnly`, `WriteOnly`, `ReadWrite`, and `None`
  to hide a folder. The most exact rule counts.
- **Default.** A program sees its own folder in `apps` and everything outside
  `apps`. Programs that manage others (LibreShop, the file manager) are listed
  with all of `apps`. Programs not started from the menu's list have no rules.
- **Reading** is enforced when the card is built: what a program may not see is
  not on it.
- **Writing** is enforced when the VM closes. Guest writes are in memory until
  then, so a rejected one needs no temporary folder: the program reads back what
  it wrote for as long as it runs, does not crash on an error it never expected,
  and the change is not copied to the folder.
- **WriteOnly** adds files. The program cannot know which names are taken, so it
  never replaces one.
- **Nothing is lost.** A program that moves a file is told that both halves
  worked. If any write was rejected, no removal is carried out in that run.
- **The log** `sd:/sd_changes.txt` lists what was written, removed and rejected.

## Consequences

- A program that keeps files in another program's folder loses them when it
  closes, without a message on screen. The log names them, and a line in
  the file allows it.
- After a rejected write, files the program deleted come back.
- This protects against mistakes, not against hostile programs: the NAND and the
  network are not covered.
- Checksums of the written files and copies of replaced ones are a possible next
  step; the log's callback (`wii_sd_set_change_fn()`) is where they would go.
