# What works, in detail

What Tucuxi emulates, part by part. The [README](../README.md) has the short
version, [TODO and project status](todos.md) what is open.

The portable parts of what follows are covered by host tests, and the items marked
**hardware** have run on a retail Wii U (Aroma).

| Area | State |
|---|---|
| CPU | Broadway interpreter: integer, floating point, paired singles (including quantized loads/stores), the supervisor model (SPRs, BATs, exceptions, decrementer), the instruction cache and the locked cache. Unmodified libogc programs run to completion. A same-ISA block recompiler with block chaining runs guest code natively on the Wii U, falling back to the interpreter per instruction (**hardware**). |
| Memory | Guest MEM1/MEM2 mapped into the Wii U address space with `OSMapMemory` (**hardware**). |
| IOS | IPC mailbox with asynchronous replies and interrupts; ES serving an installed title's contents (the menu or `tools/wad.py` installs a WAD with the user's own key); STM power and reset events; `/dev/fs` with a NAND in one checked file and a generated SYSCONF; `/dev/di` with ISO and WBFS images, started through their own loader (**hardware**: WiiWare titles and a disc game). |
| SD card and network | A FAT32 SD card backed by a folder, and TCP/UDP sockets with host name lookups (**hardware**: LibreShop downloads and installs an app). No USB storage. |
| Input | An emulated Bluetooth controller and a paired virtual Wii Remote that libogc's and the Nintendo SDK's Bluetooth stacks accept. On the Wii U the GamePad's buttons, or a real Wii Remote, drive it (**hardware**: `wpad_test`). The GamePad's touchscreen is the pointer, and its tilt is passed on. A Nunchuk is emulated (**hardware**: WiiDoom), and a settings file maps the GamePad's buttons and sticks. One player only; no gyroscope or Classic Controller. |
| Audio | DSP emulation of the mailbox protocol, the SDK's AX command lists and libogc's ASND and AESND mixers, played on the TV and GamePad, and stretched when the guest is too slow (**hardware**: OpenHCL). |
| Video | Video interface with retrace interrupts timed from the guest's own timing registers; the external framebuffer is converted to RGB with integer maths and shown at whole-number scales on the TV and GamePad; [480i is shown as whole frames](video-output.md) (**hardware**: libogc console programs show their text). |
| Graphics | GX command capture and decode, XF transform, indexed vertex arrays, texture decoding (every GX format, cached across frames), TEV shaders generated per state and compiled on the console, an offscreen EFB, and EFB copies as textures (**hardware**: a libogc spinning triangle runs at 60 fps, and textured 2D and 3D homebrew draws correctly). Lighting, culling, scissor, mipmaps, fog, logic operations, depth textures and converted EFB copies work too (**hardware**). Four features are missing, indirect textures among them ([graphics list](graphics.md)). |
| Speed | `gx_cpu_bench` on the Wii U: 22.4 MIPS and 42 fps with the recompiler before the speed work in 0.4.0, against 3.98 MIPS with the interpreter (**hardware**). An idle guest skips to its next retrace and sleeps, so a light guest uses little CPU (**hardware**: 8.4%). Homebrew runs at 23% to 98% of a Wii's speed in most of the programs tried, OpenHCL at 93% (**hardware**). Real games need several times more (see the [roadmap](roadmap.md)). |

## Early captures

The devkitPro threading example, an unmodified libogc console program. Its text
is the program's own framebuffer, scanned out through the emulated video
interface at 1x ([on the TV](images/wiiu-console-threading-tv.jpg)):

![The libogc threading demo's console on a Wii U GamePad](images/wiiu-console-threading-gamepad.jpg)

`gx_cpu_bench`, with its GX graphics drawn through GX2. This is the interpreter
(7.5 fps); with the block recompiler it ran at 42 fps:

![gx_cpu_bench on a Wii U GamePad](images/wiiu-gx-cpu-bench.gif)
