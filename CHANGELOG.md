# Changelog

All notable changes to WiiToWiiU are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/); versions follow
semantic versioning once there is a release to version.

## [Unreleased]

### Added

- Pinned devkitPro container build for the Wii Remote smoke test, with
  byte-identical rebuilds.
- Wii U GX2 triangle test built with wut and packaged as `.wuhb`.
- Retail hardware probes for the virtual-memory window and process privilege.
- CPU-side design: segment-table address translation, virtual supervisor, IOS
  service emulation and the execution-engine roadmap.
- Phase 1 host VM: guest memory map, DOL/ELF loaders, boot parameters and an
  integer interpreter, with 16 host tests and a devkitPPC guest fixture.
- Code standards, Doxygen configuration and API documentation.
- `tools/progress.py` plus `docs/progress.json` for weighted progress
  reporting by area.
- Forgejo Actions workflow that runs host checks and builds the Wii/Wii U
  artifacts in the pinned devkitPro image.
- Phase 2 virtual supervisor: MSR, SPRs, BATs, guest exception vectors,
  `rfi`, `sc`, DSI/ISI/program exceptions and the decrementer, with host tests.
- `vm_test` Wii U host: maps or allocates guest RAM, loads a DOL from SD and
  runs the interpreter on hardware.
- Phase 3A IPC mailbox at 0xCD000000 and the 0xCD800000 alias, with `/dev/es`,
  `/dev/fs` and `/dev/di` open/close handling, `IOS_Ioctlv` parsing and ES
  `GetTitleId`/`GetDeviceId`; host tests.
- Hardware verification: `vm_test` runs from mapped memory; DSI callbacks catch
  a bad load and resume.
- IPC hardware verification: `/dev/es` open and `ES_GetTitleId` succeed on a
  retail Wii U (`fd=1`, title id `00000001:00000002`).
- Async IPC completion, PPC IRQ flag/mask delivery through the guest external
  vector, and a fixed-capacity priority queue for IOS work.
- Hardware verification: the IRQ fixture opened `/dev/es`, caught the async
  completion IRQ and reported success (`mem80001008=1`).
- CPU bring-up fixes for unmodified libogc: low physical MEM aliases, segment
  registers, HID/GQR storage, basic FPU loads/stores, indexed access, extra
  arithmetic/logical opcodes and branch prediction handling.
- `cpu/tests/guest/libogc_probe`: minimal libogc app; reaches `KThreadIdleMain`
  with IPC IRQ pending after DSP bootstrap.
- `wii_dsp` DSPCSR/ARAM readiness model and PI IRQ registers at
  `0xCC003000`/`0xCC003004`.

### Changed

- `scripts/ppc_container.sh` now uses Apple's `container` CLI with a pinned
  image.
