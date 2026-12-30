# Architecture decisions

One ADR per decision that would be expensive to rediscover. Status values:
proposed, accepted, superseded, rejected.

| ADR | Title | Status |
|---|---|---|
| [0001](0001-address-translation.md) | Address translation for Wii software on Wii U | accepted |
| [0002](0002-core-allocation.md) | Core allocation and single-threaded IOS | accepted; core assignment superseded by 0007 |
| [0003](0003-wpad-bluetooth-emulation.md) | Wii Remote input through an emulated Bluetooth controller | proposed; implemented |
| [0004](0004-tev-on-latte.md) | TEV on Latte: how GX pixel pipelines become GX2 shaders | accepted; implemented |
| [0005](0005-host-backed-nand.md) | The guest NAND is a host directory | proposed; implemented |
| [0006](0006-shared-wiiu-host-library.md) | Shared Wii U host code lives in `lib/`, not in `tools/` | accepted |
| [0007](0007-guest-on-core-2.md) | The guest runs on core 2; GX2 and the shader cache stay on the main core | accepted; extended by 0009 (recompiler) and 0016 (GX decoding) |
| [0008](0008-launcher.md) | Launcher scope and first version | proposed; superseded in part by 0013 and 0018 |
| [0009](0009-same-isa-block-recompiler.md) | A same-ISA block recompiler for guest code | proposed; implemented |
| [0010](0010-efb-copies.md) | EFB copies: one offscreen EFB, texture aliases and presentation | accepted |
| [0011](0011-host-backed-ios-network.md) | Host-backed sockets behind the IOS network devices | accepted |
| [0012](0012-folder-synced-sd-card.md) | The guest SD card is a host folder, synced at exit | accepted |
| [0013](0013-launcher-hands-off-to-vm-test.md) | The launcher is a menu that hands the program to vm_test | accepted; the OSScreen menu superseded by 0018 |
| [0014](0014-gamepad-as-wii-remote.md) | The GamePad's touchscreen is the Wii Remote's pointer | accepted |
| [0015](0015-homebrew-dsp-mixers.md) | Homebrew sound programs are carried out, not run | accepted |
| [0016](0016-gx-decoding-on-another-core.md) | Decoding the guest's GX commands on another core | proposed; implemented |
| [0017](0017-settings-file.md) | Settings are an INI file that people edit | accepted |
| [0018](0018-menu-drawn-with-gx2.md) | The menu is drawn with GX2, from code that also runs on the host | accepted |
| [0019](0019-sd-card-permissions.md) | Each program sees its own part of the SD card | accepted |
| [0020](0020-nand-file-and-installer.md) | The NAND is one checked file, managed from the menu | proposed |
| [0021](0021-settings-per-title.md) | Titles have settings of their own, changed in the menu | accepted |
| [0022](0022-disc-images.md) | Disc images are read as they are, and the disc's own loader runs | accepted |

When a decision changes, add a new ADR that supersedes the old one instead of
rewriting history. Keep the context section honest about what was known at the
time.
