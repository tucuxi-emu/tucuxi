# ADR 0005 — The guest NAND is a host directory

Date: 2026-12-13
Status: proposed; implemented. In use on a Wii U through `vm_test`, whose guests
read the generated SYSCONF; `isfs_probe` has not been run there. On the Wii U a
single file takes its place ([ADR 0020](0020-nand-file-and-installer.md))

## Context

Wii software reaches the NAND through IOS's FS module: ioctls on `/dev/fs`
(create, delete, rename, list, attributes, usage) and descriptors opened on
file paths (`IOS_Open("/shared2/sys/SYSCONF", 1)`, read, write, seek).
libogc's `SYS_Init` reads SYSCONF and `setting.txt` this way, `WPAD_Init`
needs `BT.DINF` from SYSCONF before it starts Bluetooth, and games keep their
saves under `/title/<id>/data`.

The VM needs a backing store that works on the host (`run_guest`, CI) and on
the Wii U (`vm_test`, files on the SD card through newlib/wut). Options:

1. **NAND image**: a dump (`nand.bin`) with the real FFS: superblocks, FAT,
   FST, ECC and per-console AES/HMAC keys. Faithful, but needs a console's
   keys and a full FFS implementation, cannot be inspected with normal tools,
   and turns every save into a cluster-allocation problem.
2. **Host directory**: map each NAND path to a file under a root directory,
   as Dolphin's `HostFileSystem` does. Simple, inspectable, and the same
   stdio/dirent calls work on Linux, macOS and Wii U newlib.
3. **In-memory tree**: fast and portable, but saves vanish when the VM exits.

The IOS code runs single-threaded on the guest core (ADR 0002), so blocking
host file calls in an IPC handler are acceptable as long as they stay short.

## Decision

The guest NAND is a host directory (option 2).

- `cpu/src/nand.c` (`wii_nand`) implements the FS operations on a root
  directory and returns IOS FS result codes (`-101` invalid, `-105` exists,
  `-106` not found, ...). `cpu/src/ios.c` routes `/dev/fs` ioctls and every
  `IOS_Open` path outside `/dev/` to it.
- Host calls outside C99 (stat, mkdir, rmdir, opendir) are isolated in
  `cpu/src/nand_host.c`.
- Every guest path passes the IOS rules (absolute, < 64 bytes, components of
  1–12 bytes, at most 8 deep) plus host-safety rules (no `.`/`..`
  components, no `\`, `:` or control characters) before it is joined to the
  root. No guest path can name anything outside the root.
- Attributes (owner, group, permissions) live in a fixed in-memory table and
  are not persisted; untracked entries report read/write for everyone.
  Permissions are not enforced.
- Missing system files are generated into the root: SYSCONF (`SCv0` image,
  `cpu/src/sysconf.c`) and an encrypted `setting.txt` for a USA NTSC console.
  Existing files are left alone, so a real console's SYSCONF can be dropped
  in.
- Roots: `run_guest` uses a fresh temporary directory unless
  `WII_NAND_ROOT=<dir>` names a persistent one (`off` disables the NAND);
  `vm_test` uses `sd:/wiiu/vm/nand`.

## Consequences

- Saves and settings are plain files a user can inspect, back up or replace.
- No console keys or NAND dumps are needed or touched.
- A NAND image is still possible later behind the same `wii_nand` API if a
  title depends on FFS details (inode numbers, exact usage figures).
- Things a host tree does not model: FST ordering of directory listings
  (names are listed in byte order), capacity limits, permission checks and
  attribute persistence. Each is a known gap rather than a silent one.
- SD card I/O on the Wii U is slow; a game that streams from the NAND may
  need caching later.
