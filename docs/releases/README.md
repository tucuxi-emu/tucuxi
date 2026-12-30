# Releases

Release notes, one file per version: [0.1.0](0.1.0.md), [0.2.0](0.2.0.md),
[0.2.1](0.2.1.md), [0.3.0](0.3.0.md), [0.4.0](0.4.0.md),
[0.4.1](0.4.1.md), [0.5.0](0.5.0.md), [0.6.0](0.6.0.md). 0.1.1 only repaired
0.1.0's source code and has no file of its own.

## The release package

Since 0.3.0, a release is **one SD card package** in
three archive formats with identical contents:

| File | For |
|---|---|
| `tucuxi-<version>.zip` | most people (Windows, macOS) |
| `tucuxi-<version>.7z` | the smallest download |
| `tucuxi-<version>.tar.gz` | Linux and scripts |
| `tucuxi-<version>.SHA256SUMS` | checking the three |

The archives hold the card's contents, not a top folder, so they extract
straight onto the SD card's root and merge with what is there:

```
wiiu/apps/launcher.wuhb                  "Tucuxi", the menu (ADR 0013)
wiiu/apps/vm_test.wuhb                   "Tucuxi VM", the VM host
wiiu/vm/console_demo.dol                 sample programs
wiiu/vm/wpad_test.dol
wiiu/vm/sd/apps/file_manager/            File Manager
wiiu/vm/sd/apps/libreshop/               LibreShop (official release)
wiiu/vm/docs/README.md                   docs/install.md
wiiu/vm/docs/configuration.md            docs/configuration.md
wiiu/vm/docs/LICENSE                     Tucuxi's licence
wiiu/vm/docs/THIRD_PARTY.md
wiiu/vm/docs/LICENSE-LibreShop.txt
wiiu/vm/docs/sources/libreshop-client-<v>-source.tar.gz
wiiu/vm/docs/VERSION.txt                 version, commit, build options
```

Nothing is placed outside `wiiu/apps` and `wiiu/vm`, and nothing the user
creates is overwritten: the guest NAND (`wiiu/vm/nand.bin`), `test.dol`, the
shader store and the user's own apps in `wiiu/vm/sd/apps` are not in the
package. Updating is extracting the new package over the old one.

The two `.wuhb` files must keep their names: the launcher starts
`wiiu/apps/vm_test.wuhb` and `vm_test` returns to
`wiiu/apps/launcher.wuhb` (`lib/include/vm/launch.h`).

## Building it

```sh
tools/release/package.sh 0.6.0
```

The script builds `vm_test` (with the recompiler, as in every
release; `TUCUXI_RECOMPILER=0` turns it off), the launcher and the two
sample programs in the pinned build image, downloads LibreShop's
official release and its source and checks both against the SHA-256
hashes in the script, assembles the tree under `build-release/` and packs
it. Packing runs on the host and needs `tar`, `zip`, `unzip`, `curl`, `python3` and
`7z` (Homebrew: `brew install sevenzip`; Debian/Ubuntu: `apt install
7zip`). Without a version it builds `dev-<commit>`.

## Third-party programs in the package

A program from outside the project may go into the package only if its
licence allows redistribution, and with everything that licence asks for.
For LibreShop (GPL-3.0) that is its licence text and its complete source
for the included version, both in `wiiu/vm/docs`, and a notice in
`THIRD_PARTY.md`. Pin the official release by URL and hash in
`package.sh`; do not rebuild or change it. Ship the version that works in
Tucuxi (LibreShop 0.3 stops at "Network configuration failed", so the
package has 0.2), and say which in the release notes.

## Making a release

1. Move the `Unreleased` entries in `CHANGELOG.md` under the new version,
   and write `docs/releases/<version>.md` (what changed, what was tried on
   hardware, known limitations, verification).
2. Run `tools/check.sh` and `tools/ci-devkitpro.sh`.
3. Build the package with `tools/release/package.sh <version>`, extract it
   onto a Wii U's card and check: the menu lists LibreShop and the samples,
   each starts and returns, and LibreShop installs an app.
4. Tag the release and attach the four files; the release notes link
   `docs/install.md`.
