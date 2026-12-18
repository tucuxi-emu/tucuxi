# 240p Test Suite (Wii) under Tucuxi

Notes from reversing `boot.dol`, the Wii build of Artemio Urbina's
[240p Test Suite](https://github.com/ArtemioUrbina/240pTestSuite), and from
booting it on the host VM. It records what the title needs, which parts of
Tucuxi it exercises, and the issues that stopped it — two of them fixed here.

## The artifact

| | |
|---|---|
| File | `boot.dol` (1,821,172 bytes) |
| SHA-256 | `ea2d8c109c3d9d05eb85d4882e887ea754bd9d0cfa215713bd9b987ec13d36bf` |
| Entry | `0x80003F00` |
| Text | `0x80003F00`–`0x80090384` (`0x8C484`) |
| Data | `0x800903A0`–`0x801C07D4` (`0x130434`) |
| BSS | `0x801C07D4` + `0xC5184`, ending at `0x80285958` |
| Console | Wii (a GameCube build of the same source links at `0x80003100`) |

It is the upstream Wii port (`240psuite/Wii/240pSuite`, `-DWII_VERSION`), not a
retail title: no apploader, no disc, no TMD. The linker addresses above are the
homebrew default, and the DOL is loaded as-is.

### Build fingerprint

Strings in the image name the toolchain, which matters because the boot code
below is libogc's, not the SDK's:

- `libogc2/devkitPPC` — [libogc2](https://github.com/extremscorner/libogc2),
  the fork the port's `Makefile` builds against (`libogc2/wii_rules`).
- `newlib-4.6.0.20260123` — a devkitPPC from the 2026 toolchain.
- `1.3.1.zlib-ng`, `mxml: %s`, `FAT32`/`EXFAT`/`MSDOS5.0` banners, lwbt/BTE
  HCI strings (`HCI_MODE_CHANGE`, `/dev/usb/oh0`) — zlib, mxml, libfat and the
  Bluetooth stack linked into the image.

The guest never calls the SDK's `OSInit`; its boot path is
`libogc/ogc_crt0.S` → `SYS_Init`, which is why several Tucuxi behaviours that
were written for SDK titles (IOS version checks, apploader-built boot
information) are not what this title depends on.

## Boot path

The entry code matches `libogc/ogc_crt0.S` instruction for instruction, so the
whole sequence can be named from libogc2's source and checked against the
disassembly:

| Address | Code |
|---|---|
| `0x80003F00` | `__app_start`, the `_arg`/`_env` magic words, three branches |
| `0x800555C0` | `__InitBATS` |
| `0x80003F90` | `__InitGPRS` (clears r0–r31, sets r1/r2/r13) |
| `0x8000402C` | `__InitHardware` (`__InitPS`, `__InitFPRS`, `__InitCache`) |
| `0x80055B70` | `__InitSystem` |
| `0x800653EC` | `__CheckARGV` |
| `0x80078B88` | `memset`, used to clear sbss and bss |
| `0x800547F4` | `SYS_Init` |

`SYS_Init` (`libogc/system.c`) is where the hardware and the runtime come up:
`__sysarena_init`, `__ipcbuffer_init`, the LWP heaps and queues,
`__exception_init`, `__systemcall_init`, `__decrementer_init`, `__irq_init`,
`__exi_init`, `__si_init`, `__lwp_sysinit`, `__dsp_bootstrap`,
`__memprotect_init`, `__IPC_ClntInit`, then `__lwp_thread_startmultitasking`.

`__lwp_sysinit` creates two threads: an idle thread running `idle_func()`
(`sync; mtmsr` with MSR[POW]; `isync`; branch back) and the main thread running
`__crtmain`, which reaches the suite's `main`. Everything the title does after
that point runs on `__stack`, allocated in libogc's BSS at `0x80276xxx`.

`main` then does, in order (`240psuite/source/240psuite.c`):

1. `ControllerInit()` — `PAD_Init()`, then `WPAD_Init()`, which opens
   `/dev/usb/oh0`, starts the BTE stack and registers the WPAD threads.
2. `LoadOptions()` — `InitFS()`: `__io_wiisd.startup()` on `/dev/sdio/slot0`,
   then `InitUSB()` polling `/dev/usb/ven` for 10 seconds, then
   `sd:/240pSuite/options.xml` through libfat and mxml.
3. `InitVideo()` — `VIDEO_Init()`, `VIDEO_GetPreferredMode()`,
   `CONF_GetDisplayOffsetH/AspectRatio/Video/EuRGB60`, four
   `SYS_AllocateFramebuffer()` calls (two 640×480p, two 640×528p), then
   `VIDEO_Configure()`/`VIDEO_Flush()` for 240p.
4. `InitGX()`, `SetupGX()`, `LoadFont()`, `LoadScanlines()`, `DrawIntro()`.
5. `LoadImageMemCpy()` for the background and SD-card art, then the menu loop:
   `EndScene()` → `GX_CopyDisp()` → `VIDEO_Flush()` → `VIDEO_WaitForFlush()`,
   `ControllerScan()`, `SYS_MainLoop()`.

### What it reads from IOS

| Path | Used by |
|---|---|
| `/dev/es` | `SYS_Init` → `ES_GetTitleID` for the device/title identity |
| `/shared2/sys/SYSCONF` | `CONF_GetPadDevices`, `CONF_GetVideo`, `CONF_GetEuRGB60`, `CONF_GetDisplayOffsetH`, `CONF_GetAspectRatio` |
| `/title/00000001/00000002/data/setting.txt` | `WII_Initialize`, region/video mode |
| `/shared2/sys/NANDBOOTINFO` | `WII_Initialize` |
| `/dev/usb/oh0` | the BTE/WPAD Bluetooth stack |
| `/dev/stm/immediate`, `/dev/stm/eventhook` | HOME/power events for `SYS_MainLoop` |
| `/dev/sdio/slot0` | libfat SD mount (`InitSD`) |
| `/dev/usb/ven` | libfat USB mass storage (`InitUSB`) |

Everything else (textures, fonts, scanline patterns, test images) is compiled
into the DOL.

### Memory and time it needs

- **15.0 MiB of heap for textures.** The suite compresses all TPL textures into
  one zlib stream at build time (`image.c`, `cfile`). In this image the stream
  is 964,526 bytes at `0x800A3100` and inflates to **15,710,880 bytes**, held
  in a single `memalign(32, ...)` allocation for the life of the program.
- **2.5 MiB of framebuffers** from the same newlib heap (`memalign` inside
  `SYS_AllocateFramebuffer`), plus 2.5 MiB of image/BSS for the DOL itself. The
  total is about 20 MiB of the 24 MiB MEM1, which leaves little slack: the
  arena bounds decide whether the title fits.

## Issues found

### 1. The arena low bound lands inside the title (fixed)

`wii_init_boot_info()` sets arena low to `0x80004000` and arena high to
`0x817FEC60` — values that are right for the fixtures and wrong for a title
loaded at its own addresses. libogc2's newlib heap starts at arena low, so the
heap's first block sits at `0x80004000`, inside the title's own `.text`, and
the `memset` that clears it ran at `0x80004008`. After 656,905 instructions the
run reported:

```
watch: mem[0x800040EC] = 0x00000000 at pc 0x80078C50 after 656905 instructions
first unsupported: pc 0x800040EC instruction 0x00000000 lr 0x80004B50
```

`0x800040EC` is `stwu r1, -0x150(r1)`, the entry of a libogc2 routine the
startup path calls; the heap had zeroed it. On a real console the apploader (or
the launcher) sets arena low to the end of the loaded image, which is why the
title works there.

`wii_boot_set_arena_above_image()` now does that for a direct DOL/ELF load: it
takes the end of text, data and BSS, aligns it to 32 bytes and writes it to
`0x80000030`/`0x80000034` and `0x8000310C`/`0x80003110`. For this image arena
low becomes `0x80285960`, leaving 21.5 MiB of arena for the 15.7 MiB texture
buffer and the framebuffers. `run_guest` and `lib/source/machine.c` both call
it after loading.

The same fix applies to the Skyward Sword case already recorded in
[disc-images.md](../disc-images.md).

### 2. `sc` is a cache-flush sync here, not an exit (workaround)

`libogc/cache_asm.S` ends `DCFlushRange()` and `DCStoreRange()` with `sc`
followed by `blr`. The instruction raises a system call exception, and
libogc's own handler at `0xC00` performs the data-cache flush through HID0 and
returns:

```
mfhid0 r9; ori r10,r9,0x0008; mthid0 r10; isync; sync; mthid0 r9; rfi
```

`run_guest` ends the run on `sc` by default, because the fixtures exit through
it. This title therefore needs `WII_SC_HALT=0`, exactly as the SDK titles do;
with it, the guest's handler runs and the flush is a no-op in a model with no
write-back caches.

The cost is high: libogc flushes around every GX FIFO batch, and a run to the
first menu frame takes **420,084 exceptions** in 300M instructions — roughly
one per 714 instructions. That is the single largest interpreter overhead this
title produces, and a `sc` fast path for an installed `0xC00` handler would be
the most valuable optimisation for it.

### 3. libogc2's idle thread was not recognised (fixed)

`idle_func()` in `libogc/lwp.c` is not `b .`:

```
sync; mtmsr r9 (MSR[POW] set); isync; b -12
```

The interpreter only skipped `b .` and the SDK polling loop, so the idle thread
cost four instructions per tick. The title spends ten seconds in `InitUSB`'s
poll loop and would have burned about 4.9 billion instructions there.
`wii_cpu_idle_pow_loop()` now recognises the `sync`/`mtmsr`/`isync` triple and
the branch skips to the next device event like `b .`. With `WII_IDLE_SKIP=1`
the same ten seconds cost 10,063 skips and 606.8M ticks instead of billions of
instructions.

### 4. `InitUSB` polls for ten seconds when no storage is present

`InitFS()` tries the SD card, then loops for `time(0) - start < 10` seconds
calling `__io_usbstorage.startup()` every 200 ms. With no SD or USB device the
mount fails and `LoadOptions()` returns 0, which the suite accepts (options are
simply not saved). The loop only ends because `time()` advances: libogc2's
`gettimeofday` derives the time from the timebase (`mftb` / 0x39EF8B0 +
946,684,800), so a model that does not advance the timebase would hang here
forever. It does cost ten guest seconds before the video is configured.

### 5. Inflating 15 MiB of textures dominates the first seconds

The first `uncompress()` call starts at about 9.7M instructions and is still
running at 30M; the GX stream only begins after it. On hardware this is a
second or two, under the interpreter it is tens of seconds. A run to the menu
needs on the order of 2×10⁸ instructions, so this title is a good reason to
keep the recompiler on the boot path.

### 6. VI retrace interrupts are mandatory

`EndScene()` ends with `VIDEO_Flush()` and `VIDEO_WaitForFlush()`, and the
latter sleeps on `LWP_ThreadSleep(video_queue)` until the VI handler clears
`flushFlag`. A VI model that configures registers but never raises the retrace
interrupt leaves the guest in the idler for ever. With the VI model as it is,
the run reports retraces and a scanned picture:

```
vi: interrupts=942 frames=462 picture=yes 640x240p top=0x80285DA0 stride=1280
```

`wii_vi_next_event()` is also what the new idle skip uses, so VI timing and
idle skipping share a source of truth.

### 7. The GX stream is ordinary libogc GX

`InitGX`/`SetupGX` and the drawing code use `GX_Begin`/`GX_End` with
`GX_Position2f32` and `GX_TexCoord2f32`, one TEV stage, `GX_NEAR`/mipmapped
textures, plus `GX_CopyDisp` and `GX_CopyTex` (EFB → texture) for the
screenshot path. On the host the capture decodes it:

```
gx decode status=0 cp=4646 xf=1893 bp=1763087 primitives=198041 lists=0 misc=928 unknown=3709 vertices=777332 draw_done=194333
gx frame completed=194333 last draws=1 vertices=4
```

Two things to keep in mind:

- **`WII_XFB_DUMP` stays black.** The host path captures commands and builds
  frames; it does not render into the guest's XFB. The picture to look at is
  the one the GX2 renderer produces on the Wii U, not the guest's framebuffer.
- `unknown=3709` XF commands are the interesting remainder: the capture counts
  them but the frame builder ignores them, so a full comparison still needs the
  GX2 path.

### 8. Audio is libasnd, not AX

`ASND_Init()`/`ASND_SetVoice()` appear only in the sound tests
(`tests.c`), never during boot. Those tests drive libasnd's DSP microcode
directly, so they need the DSP path to execute a real ucode task rather than
the AX HLE the emulator has today. Nothing else in the title touches the DSP.

### 9. Input works through the virtual remote

The title reads a GameCube pad (`PAD_ScanPads`, `PAD_StickX/Y`) and a Wii
Remote (`WPAD_ScanPads`, `WPAD_ButtonsDown`), and treats either as the
controller. With the virtual remote connected the BT stack reaches
`connected=1 handle=1 report_mode=0x30 channels=2/2`; `reports=0` at rest is
expected, because the remote only sends input reports when something changes.
Holding A from the start with `WII_WPAD_BUTTONS=0800` produced `reports=8`,
so the path works.

## Running it

```sh
# Boot to the menu on the host VM (~2 minutes of interpreter time).
WII_IDLE_SKIP=1 WII_SC_HALT=0 \
  ./cpu/build/run_guest boot.dol 300000000

# The same run with the picture size the VI is scanning out:
WII_IDLE_SKIP=1 WII_SC_HALT=0 WII_XFB_DUMP=/tmp/240p.ppm \
  ./cpu/build/run_guest boot.dol 400000000
```

Useful addresses while debugging:

| Address | What |
|---|---|
| `0x80003F00` | `__app_start` |
| `0x800547F4` | `SYS_Init` |
| `0x80053118` | `DCFlushRange`'s `sc`, the first halt without `WII_SC_HALT=0` |
| `0x8004D8CC` | libogc2's idle loop |
| `0x800040EC` | code the boot arena used to zero |

## What is still missing

- A rendered comparison: the GX2 path has not been run against this title, so
  the decoded quads and the EFB copies have not been checked against a real
  picture.
- The 240p/288p/480p mode switch in the options menu writes VI timings
  directly through `VIDEO_Configure`; only the boot mode has been exercised.
- `GX_CopyTex` (EFB → texture) drives the screenshot and motion-blur tests and
  is only known to decode, not to produce the right pixels.
- The sound tests need libasnd's ucode to run.
