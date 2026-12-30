# Phase 3 — IOS IPC and the boot path

Status: 3A, interrupts and libogc run on hardware; 3B is enough for homebrew and
for a WiiWare title on the host VM. A made-up disc boots; no real one
has been tried yet.
Parent: `docs/cpu-side.md`, follows `docs/phase2.md`

## Goal

Give guest software a working IOS: the IPC mailbox first, then enough of ES, FS
and DI for libogc homebrew, then a first retail boot path.

The hardware probe settled two prerequisites:

- guest DSI callbacks catch a fault and resume (`dar=A0000000`,
  `dsisr=40000000`), so fault-driven MMIO remains viable;
- `vm_test` runs a DOL from mapped MEM1/MEM2 on hardware, so the VM host is
  sound.

## 3A — IPC mailbox (implemented, hardware-verified)

The IPC guest fixture ran on a retail Wii U:

```
memory=mapped
program=dol
halt=sc
r3=00000001
mem80001000=00000001
mem80001004=00000000
mem80001008=00000001
mem8000100C=00000002
```

That is: `/dev/es` opened as fd 1 (`result=0`), and `ES_GetTitleId`
returned `00000001:00000002`. It proves the mailbox, physical-pointer
translation, ioctlv vector walk and the ES stub on real hardware.

The follow-up IRQ fixture also passed:

```
halt=sc
r3=00000001
mem80001000=00000001
mem80001004=00000000
mem80001008=00000001
```

`mem80001008=1` is written by the external IRQ handler. That proves async
completion, PPC flag delivery, W1C acknowledgement and guest resume.

`cpu/src/ios.c` models the four IPC registers at `0xCD000000` (libogc's base)
and the `0xCD800000` alias:

| Offset | Register | Behaviour |
|---|---|---|
| 0x0 | PPCMSG | guest request pointer (physical address) |
| 0x4 | PPCCTRL | X1 starts a request; reply sets Y1/Y2 |
| 0x8 | ARMMSG | request pointer echoed on completion |
| 0xC | ARMCTRL | stored |

On an X1 write the model reads the 32-bit request header from guest memory,
translates the physical pointer to a guest address, handles open/close and
writes `result`/`fd` back before setting the reply bits. Unknown paths return
`-6` and unknown commands `-4`.

The mailbox is now asynchronous: the X1 write acknowledges the request and
marks a completion pending; `wii_ios_tick` publishes ARMMSG/reply bits and
raises `WII_IRQ_PI_ACR` at a CPU safe point once `WII_IOS_REPLY_LATENCY` has
passed. A polling guest still works, because the tick keeps running. libogc uses a two-phase handshake:
the reply handler writes the reply acknowledge, then the ACR register at
`0xCD000030` schedules a second mailbox interrupt. The tick publishes that
acknowledge state so libogc can release the request and send the next one.

Tests (`cpu/tests/test_ios.c`) cover ES open, reply bits, close and an unknown
path.

## 3B — IOS services

Implemented:

- ES: `GetTitleId` (0x20), `GetDeviceId` (0x07), the data directory (0x1D), and
  opening, reading, seeking and closing the contents of an installed title
  (0x09, 0x0A, 0x0B, 0x23). `tools/wad.py` installs a WAD into the NAND folder,
  and the menu lists what is there (`wii/title.h`).
- `/dev/fs` with NAND files, and `/dev/di` over ISO and WBFS images (both below).
- `/dev/sdio/slot0`: an SD card made from a host folder
  ([ADR 0012](decisions/0012-folder-synced-sd-card.md)).
- `/dev/net`: TCP and UDP sockets, link status and NWC24 startup
  ([ADR 0011](decisions/0011-host-backed-ios-network.md)).
- `/dev/stm`: power and reset events.
- `/dev/usb/oh1/57e/305`: the Bluetooth dongle (below).

Next:

1. More ES ioctlvs: title lists, TMD and ticket views. Signature checks are
   intentionally absent.
2. A real disc to its title screen, on the host and then on a Wii U
   ([disc images](disc-images.md)).
3. USB storage.

### `/dev/di`

`cpu/src/disc.c` reads ISO and WBFS images and their partitions
([ADR 0022](decisions/0022-disc-images.md)), `cpu/src/di.c` holds the one in the
drive, and `wii_ios_attach_di()` routes `/dev/di` to it. The command block is
0x20 bytes and positions in it are 32-bit words, so the byte offset of a read is
`position * 4`. Read (0x71) gives decrypted data of the partition that
OpenPartition (0x8B, an ioctlv) opened, and a security error without one.
UnencryptedRead (0x8D) reads the system area (0..0x50000 bytes), and fails as a
drive does just past the end of a disc. RequestError (0xE0) says why the drive
refused. Results are Dolphin's DI result codes: 1 success, 2 drive error, 16 read
timed out, 32 security error, 64 verify error, 128 bad argument.

An image that is no Wii disc is read as stored, without partitions. `run_guest`
starts the game on an image given as its program, and puts one in the drive with
`WII_DISC_IMAGE`; `WII_OTP` names the OTP dump with the console's keys. Not
implemented: OpenPartition with a ticket of the caller's, and changing discs.

### `/dev/fs` and the NAND

The NAND is a host directory ([ADR 0005](decisions/0005-host-backed-nand.md)):
NAND path `/shared2/sys/SYSCONF` is `<root>/shared2/sys/SYSCONF`.
`cpu/src/nand.c` (`wii_nand`) implements the FS operations and returns IOS FS
codes; `cpu/src/ios.c` routes requests to it once `wii_ios_attach_nand` has
been called. Without a NAND, `/dev/fs` opens but its ioctls return -4 and
other paths -6, as before.

| Request | Layout (libogc `isfs.c`) | Result |
|---|---|---|
| `IOS_Open(path, mode)` outside `/dev/` | mode 0–3 | fd, -106, -101, -109 |
| `IOS_Read` / `IOS_Write` | buffer, length | bytes moved, -102 wrong mode |
| `IOS_Seek` | offset, whence 0/1/2 | new position; -101 outside the file |
| ioctl 2 GetStats | out 0x1C: 7 words | 0 |
| ioctl 3/9 CreateDir/CreateFile | in 0x4C attribute block | 0, -105, -106 |
| ioctlv 4 ReadDir | 1+1 (count) or 2+2 (names) | 0, -101 for a file |
| ioctl 5/6 SetAttr/GetAttr | attribute block / path → block | 0, -106 |
| ioctl 7 Delete | path (64) | 0, -106; directories recursively |
| ioctl 8 Rename | old + new path (128) | 0; replaces a target of the same kind |
| ioctl 10 SetFileVerCtrl, 13 Shutdown | ignored | 0 |
| ioctl 11 GetFileStats (file fd) | out: size, position | 0 |
| ioctlv 12 GetUsage | 1 in, 2 out: clusters, inodes | 0 |
| ioctl 1 Format | — | -102 (refused) |

The attribute block is u32 owner, u16 group, path[64], owner/group/other
permission bytes, attribute byte. Paths must be absolute, shorter than 64
bytes, with 1–12-byte components and at most 8 of them (-110 beyond).
`.`/`..` components, `\`, `:` and control characters are rejected so a path
cannot leave the root. ReadDir lists names in byte order, packed with NUL
separators, and hides host entries IOS could not name.

Missing system files are generated into the root (`cpu/src/sysconf.c`):

- `/shared2/sys/SYSCONF`, 0x4000 bytes: `SCv0`, item count, offset table plus
  an end offset, items (type in bits 5–7 and name length − 1 in bits 0–4 of
  the first byte, then name and data), `SCed` at 0x3FFC. Items: `BT.DINF`
  (0x461; the hosts register the virtual remote in it), `BT.CDIF` (0x205), `BT.SENS`, `BT.BAR`,
  `BT.SPKV`, `BT.MOT`, `IPL.CB`, `IPL.AR` (4:3), `IPL.SSV`, `IPL.LNG`
  (English), `IPL.SADR` (0x1007, USA), `IPL.CD`, `IPL.CD2`, `IPL.EULA`,
  `IPL.PGS` (interlaced), `IPL.E60` (off, also in a SYSCONF that is already
  there: the video is NTSC), `IPL.DH`, `IPL.SND`, `IPL.IDL`,
  `IPL.NIK`, `IPL.PC`, `NET.WCFG`. Sources: WiiBrew, libogc `conf.c`,
  Dolphin `SysConf.cpp`.
- `/title/00000001/00000002/data/setting.txt`: `AREA=USA`, `VIDEO=NTSC`,
  `GAME=US`, ... XOR-encrypted with the rotating key `0x73B5DBFA`.
- The directories `/shared2/sys`, `/title/00000001/00000002/data` and `/tmp`.

Roots: `run_guest` makes a temporary directory per run and deletes it at
exit; `WII_NAND_ROOT=<dir>` keeps a persistent one and `WII_NAND_ROOT=off`
disables the NAND. `vm_test` uses `sd:/wiiu/vm/nand`.

Verified by `cpu/tests/test_nand.c`, `cpu/tests/test_ios_fs.c` and the
libogc fixture `cpu/tests/guest/isfs_probe`, which runs every ISFS call above
and reads CONF settings (`mem[0x80001000..0C] = 0, 0, 1, 0x58`).

Not modelled: owner and permission checks (every caller has full access),
attributes across runs (they are kept in memory), FST order in listings, and
capacity limits. libogc's setting.txt getters work: `CONF_GetRegion`,
`CONF_GetArea` and `CONF_GetVideo` return US, USA and NTSC (they needed
`eqv`, which newlib's `strchr` uses).

## IRQ and scheduling

- `wii_irq` models PI cause/mask at `0xCC003000`/`0xCC003004`, with
  write-one-to-clear flags and the IPC/ACR bit at 14.
- `wii_cpu` delivers a pending enabled IRQ through the guest external vector
  `0x80000500`, latches until `rfi`, and calls an optional tick callback before
  each instruction.
- `wii_pqueue` is a fixed-capacity binary heap ordered by `(priority, sequence)`
  meant for internal IOS work. It is tested, but nothing uses it yet.

The mailbox stays FIFO.

## 3C — libogc and interrupts (done)

Running unmodified libogc needed more than IPC, and all of it exists now:

- external interrupt delivery at vector `0x80000500`;
- Hollywood IRQ cause registers in the MMIO map;
- guest threads/scheduler (libogc waits on LWP queues inside the IRQ handler);
- FPU instructions used by the C runtime.

What is left is testing guest threads on purpose (issue #18): homebrew uses
them, but no fixture does.

## Threading and core allocation

IOS is single-threaded by decision; see
[ADR 0002](decisions/0002-core-allocation.md). The guest's thread advances the
IOS state machine, and GX2 belongs to the main thread
([ADR 0007](decisions/0007-guest-on-core-2.md)). This is why the IPC model has no
locks and no host callbacks.

## libogc probe

`cpu/tests/guest/libogc_probe` is a minimal unmodified-libogc app that opens
`/dev/es` and reads the title id. The host VM reaches `main`, completes
`IOS_Open` and `ES_GetTitleID`, writes the result words and exits through the
fixture's intentional `sc`. CI runs it. Many larger libogc programs have since run
on a Wii U ([homebrew list](homebrew.md)).

The final blockers were RI not clearing on exception entry, IOS using the
external-entry latch instead of RI for dispatcher lifetime, missing high
multiply and timebase-write instructions, and missing CR logical operations.
The OPEN reply now returns its descriptor in `result`, where libogc reads it.

Instructions added to get there: low physical MEM aliases, segment registers,
HID/GQR/L2CR SPR storage, FPU load/store basics, indexed loads/stores, `mfcr`,
`mtcrf`, `cntlzw`, `divwu`, `subfe`, `subfc`, `adde`, `addic.`,
`subfic`, `mftb`, `lwarx`/`stwcx.`, and the branch-prediction bit in `bc`.
`wii_dsp` models DSPCSR/ARAM readiness so `SYS_Init` can pass the DSP bootstrap.

## WPAD input foundation

`cpu/src/wpad.c` owns a platform-neutral four-slot Wii Remote model: connected
state, held/down/up buttons, accelerometer samples, IR pointer, extension
buttons and battery level. On the Wii U, `lib/source/wpad.c` feeds it from the
GamePad or a real Wii Remote; `run_guest` feeds it from environment variables.

Guests read it through the emulated Bluetooth controller below. An internal
`/dev/wpad` vIOS probe (`WII_WPAD_IOCTL_READ`, exercised by
`cpu/tests/guest/wpad_input`) also exposes it. The probe is a test aid, not the
retail WPAD ABI.

### Emulated Bluetooth controller

The retail path (ADR 0003): vIOS exposes
`/dev/usb/oh1/57e/305`, the Bluetooth dongle, and `cpu/src/bt.c` answers the
HCI commands libbte sends through it. libogc's own stack therefore runs
unmodified, as a retail game's WPAD library would.

What works today, verified by `cpu/tests/guest/bte_init`:

- USB V0 control messages (HCI commands), interrupt reads on endpoint `0x81`
  (HCI events) and bulk transfers on `0x82`/`0x02` (ACL).
- Every command is answered with Command Complete. Controller info (version,
  BD_ADDR, features, buffer sizes) is plausible for the Wii's Broadcom part.
  The vendor patch upload is accepted, and stored link keys can be read,
  written and deleted.
- Reads wait in IOS until data arrives, as on hardware. The request is acked
  at once, and its reply is queued.
- Replies leave through a queue, one at a time. Each reply waits for the
  guest's Y1 (PPCCTRL bit 2). The guest's IOS buffers are freed correctly
  because the reply moves the original command to +8 and writes `IPC_CMD_REPLY`
  at +0, as hardware IOS does.

Beyond the controller, `cpu/src/bt_remote.c` is one virtual Wii Remote. It
answers HCI Inquiry and Remote Name Request, completes Create and Accept
Connection, and carries L2CAP signalling: it accepts the SDP and HID control
channels, sends its own configuration requests, accepts the HID interrupt
channel libbte opens, and speaks HIDP. It acknowledges output reports,
answers status requests and the accelerometer calibration read at EEPROM
0x16, and streams reports 0x30 to 0x37 when the host input model changes,
with the acceleration against that calibration and, once the guest has
enabled the camera (0x13 and 0x1A), the infrared dots.
The `wpad_pair` fixture drives the whole path with libogc's own stack:
`WPAD_Init` reaches `WPAD_STATE_ENABLED`, `WPAD_StartPairing` finds the
remote, `WPAD_Probe(0)` returns `WPAD_ERR_NONE`, and the first data report
carries the buttons injected with `WII_WPAD_BUTTONS`. The virtual remote is
already paired in SYSCONF and also carries a Nunchuk. The path works on a retail
Wii U with `wpad_test` and with homebrew.

On the Wii U a `padscore` backend (`lib/source/wpad.c`) reads the real Wii Remotes
on all four channels and maps buttons, accelerometer, IR and Nunchuk into the same
`wii_wpad` model. The guest sees only the first: one virtual remote, for slot 0, is
attached to the emulated controller. Without a real remote on channel 0, the
GamePad stands in, through the mapping in the [settings file](configuration.md). A real remote with a Nunchuk plays WiiDoom;
its acceleration and infrared dots have not been checked on a console.

## Tests

- Host: `wii_cpu_tests`, including IOS open/close, ES `GetTitleId`, async
  completion/IRQ, external IRQ delivery, the priority queue, and the NAND,
  SYSCONF and `/dev/fs` tests.
- Hardware: `vm_test` runs an IRQ fixture that opens `/dev/es`, waits for the
  async completion IRQ, clears the PPC flag and reports fd/open result/success.
- CI: the host job runs the IOS tests; the devkitPro job builds `vm_test` and
  runs the libogc fixtures against a native host build.

## Risks

- IPC bit semantics are easy to get wrong. Replies wait in a queue of 32 and leave
  one at a time; one that does not fit is dropped and counted.
- Physical-pointer translation assumes the Wii MEM1/MEM2 layout; keep it in one
  helper.
- ES signature bypass is a compatibility decision, not an accident: document it
  per service.
