# lib — shared Wii U host code

The vm-test application is bit complicated for my liking. When I designed the
tools directory I did not intend on super complicated applications so this is
going to decouple that complexity.

`tools/` is for small, self-contained programs and scripts. Code that a Wii U
VM host needs, and that more than one program could reuse, lives here as a
library instead of inside a program's `source/` directory. `vm_test` is the
first user.

## Contents

| Path | What |
|---|---|
| `include/vm/machine.h` | `vm_machine`: a whole guest machine (RAM, vIOS with IRQ, DSP, Bluetooth and WPAD, host-backed network, the SD-card NAND, DOL and disc loading, the CPU and its device tick); start here for a new host |
| `include/vm/display.h` | `vm_display` (in `tucuxi_vm_gx`): the guest's GX output on the TV and GamePad: the `wii_gpu` device on the machine, a gxToGx2 renderer (TEV shaders once `vm_display_set_shaders()` is called), the handoff of completed frames and their decoded textures from the guest thread to the presenting thread (at most one per refresh), and the `gx ...` summary line |
| `include/vm/shader_compiler.h` | `vm_shader_compiler` (in `tucuxi_vm_gx`, when CafeGLSL is found): the shader compile thread, on the main core below the main thread's priority (ADR 0007) or on core 2 when the guest has the main core, fed from the `gx_shader_cache` table once per refresh, compiling GLSL a callback writes from each shader ID |
| `include/vm/shader_blob.h` | A compiled pixel shader as bytes and back (registers, program, uniform, sampler and loop tables with names), for the shader store; every shader in the table is blob-built |
| `include/vm/runner.h` | `vm_runner` (in `tucuxi_vm_gx`): the guest on its own thread and core, running frame by frame, publishing each completed frame, and reporting through callbacks on that thread |
| `include/vm/gx_worker.h` | `vm_gx_worker` (in `tucuxi_vm_gx`): decodes the guest's GX commands on another core (ADR 0016); started with `vm_display_start_gx_worker()`, off unless a program asks |
| `include/vm/file.h` | `vm_read_file`: read a whole file (DOL, shader) into memory |
| `include/vm/config.h` | `vm_config_load`: the user's settings from `sd:/wiiu/vm/config.ini` (ADR 0017), and a file with the defaults when there is none; `wii/config.h` reads the text |
| `include/vm/console_keys.h` | `console_keys_read`: the console's own keys, through Aroma's Mocha, or from the user's dump of them on the SD card |
| `include/vm/build.h` | Whether this is the release or Tucuxi Dev (`TUCUXI_DEV`, `tools/dev-build.sh`), and the names that differ |
| `include/vm/session.h` | `vm_session_*`: a folder of reports for each run of the development build, with a `wii/session.h` record of what ran |
| `include/vm/launch.h` | `vm_launch_*`: the launcher's hand-off to the VM host (ADR 0013): the launch request file on the SD card and starting a bundle through Aroma's RPX loader |
| `include/vm/audio.h` | `vm_audio_*`: the guest's audio DMA on the TV and GamePad, through two looping AX voices fed from the portable `wii/audio_ring.h` and `wii/audio_stretch.h`; `vm_machine_init()` starts it |
| `include/vm/memory.h` | `vm_memory`: guest MEM1/MEM2, mapped at `0xA0000000`/`0xA2000000` with `OSAllocVirtAddr` + `OSMapMemory`, or flat heap buffers if the mapping is refused |
| `include/vm/perf.h` | `vm_perf`: guest MIPS, guest frame rate and busy time, as a run summary and two-second interval reports |
| `include/vm/frame_dump.h` | `vm_frame_dump`: saves how one frame is drawn, step by step, for `tools/frame_dump.py` (setting `frame_dump`) |
| `include/vm/profiler.h` | `vm_profiler`: a thread on another core that samples what the guest's core is doing (`wii/profile.h` counts the samples) |
| `include/vm/raw_device.h` | `vm_raw_device`: the sectors of a USB drive or the SD card, for reading only, through Aroma's Mocha |
| `include/vm/usb_files.h` | `vm_usb_files_mount`: the files of a FAT32 or exFAT USB drive under `usb:/`, for `fopen()` and `opendir()`, reading only; `wii/drive_files.h` reads the file system with FatFs |
| `include/vm/codegen.h` | `vm_codegen`: the Wii U codegen area, allocated and sealed through the RW/RX path the hardware probe proved (ADR 0009) |
| `include/vm/recomp.h` | `vm_recomp`: the block cache and dispatcher; compiles a guest block on first use and calls it from the codegen area |
| `include/vm/wpad.h` | `vm_wpad_*`: the padscore backend that feeds connected Wii Remotes, or the GamePad through a `wii/pad_map.h` mapping, into the guest's `wii_wpad` model |
| `include/vm/canvas.h` | `vm_canvas` (in `tucuxi_ui`): a list of 2D shapes, images and text for menus, laid out in the program's own units; portable |
| `include/vm/canvas_gx2.h` | `vm_canvas_gx2` (in `tucuxi_ui`): draws canvases with GX2, with one shader compiled by CafeGLSL at start |
| `include/vm/overlay.h` | `vm_overlay_text`, `vm_overlay_draw` (in `tucuxi_ui`): the debug numbers over a program's picture; portable |
| `include/vm/font.h`, `include/vm/ttf.h` | `vm_font` and `vm_ttf` (in `tucuxi_ui`): UTF-8, measuring, cutting and wrapping text; glyphs of a TrueType font drawn by FreeType as they are needed; portable |
| `include/vm/png.h` | `vm_png_fit` (in `tucuxi_ui`): an untrusted PNG, within limits, fitted into a small RGBA picture; portable |
| `source/*.c` | The implementations, one per header |
| `CMakeLists.txt` | The static libraries: `tucuxi_wii` (the portable VM from `cpu/src`, compiled for the Wii U), `tucuxi_vm` (this directory, linking `tucuxi_wii`), `tucuxi_vm_gx` (the GX path, when gxToGx2 is present) and `tucuxi_ui` (2D drawing for menus, when CafeGLSL, FreeType and libpng are present; without the VM or gxToGx2) |

## Using it

The library calls coreinit, so it builds only with the wut toolchain (the
build container). Only the portable parts of `tucuxi_ui` are built and tested on
the host, by the launcher's tests ([2D drawing](#2d-drawing)).
From a program's `CMakeLists.txt`:

```cmake
if(NOT DEFINED LIB_DIR)
	set(LIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../lib")
endif()
add_subdirectory(${LIB_DIR} ${CMAKE_CURRENT_BINARY_DIR}/lib)
target_link_libraries(${PROJECT_NAME} PRIVATE tucuxi_vm)
```

That one line is the whole VM: `tucuxi_vm` links `tucuxi_wii`, the portable
VM from `cpu/src` compiled for the Wii U, and gives the program both
`lib/include` and `cpu/include`, so it never lists `cpu/` sources itself
(override their location with `CPU_DIR`). Then include what you need,
usually `vm/machine.h`.

For graphics, also link `tucuxi_vm_gx` when it exists
(`if(TARGET tucuxi_vm_gx)`). It brings the `wii_gpu` device and the gxToGx2
sources, defines `WII_HAVE_GXTOGX2` and provides `vm/display.h`. Point
`GXTOGX2_DIR` elsewhere to build without it.

A host is then little more than this (see `tools/wiiuprogs/vm_test` for the
whole program, including the `vm_display` loop):

```c
static vm_machine machine;
char error[128];
if (vm_machine_init(&machine, "TEST", error, sizeof(error))) {
   uint32_t entry = 0;
   if (WHBMountSdCard()) {
      vm_machine_attach_sd_nand(&machine, NULL);
      vm_machine_load_dol(&machine, path, &entry, error, sizeof(error));
   }
   vm_machine_start(&machine, entry);
   wii_cpu_run(&machine.cpu, 1000000);
   vm_machine_destroy(&machine, NULL);
   WHBUnmountSdCard();
}
```

With graphics, the loop is:

```c
static vm_display display;  // large, and the machine's tick points into it
static vm_runner runner;    // holds the guest thread's stack
vm_display_init(&display, &machine, "/vol/content/pos_col_shader.gsh");
vm_runner_start(&runner, &machine, &display, 2, max_steps, on_interval, on_done, ctx);
while (WHBProcIsRunning()) {
   vm_display_present(&display, clear_rgb);  // next frame, TV + GamePad, vsync
}
vm_runner_join(&runner);    // stops the guest if it still runs
vm_display_free(&display);
```

What stays in a program: what it loads and why, when to stop, and its own
reporting (`vm_test`'s fallback program, result file and status colours).

### Threads

| Core | Interpreter | Recompiler |
|---|---|---|
| 0 | GX decoding, when a program starts `vm_gx_worker` | the same |
| 1 | Main thread (ProcUI and GX2); shader compiling below it | Main thread; the guest below it |
| 2 | Guest | Shader compiling, the profiler |

With the interpreter the guest runs on core 2 (ADR 0007, which revises ADR 0002's
core assignment). Recompiled code can run only on the codegen core, core 1, so
there the guest shares it with the main thread (ADR 0009), and the compile thread
moves to core 2. GX decoding on core 0 is ADR 0016. Keeping GX2 on the main
core avoids coordinating ProcUI's foreground release (HOME) across cores, and
hardware runs showed core 2's smaller L2 cache does not slow the interpreter.

The threads meet only at frame boundaries: completed frames go through two
`OSMessageQueue`s of handoff slots, and the run's status through atomics.
Code a `vm_runner` callback runs is on the guest thread; GX2 calls belong on
the presenting thread only.

Rules measured on hardware:

- Nothing on the main thread touches the SD card while presenting. One file
  write stalled presenting for 500 ms; the shader store's reads and writes
  belong on the compile thread or an I/O thread.
- The main thread never waits on the compile thread (its queue operations
  do not block), so a compile can at worst delay it by a preemption, never
  hold it. 1.1 s of continuous compiling delayed no refresh.
- Shader programs CafeGLSL writes must be flushed for the GPU
  (`GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, ...)`) before the first
  draw with them: CafeGLSL does not, and a stale program hung the GPU for
  1.05 s on first use. `vm_shader_compiler_pump()` flushes each shader as
  it arrives.
- The renderer allocates at init only, so drawing never waits on the
  allocator's lock, which the compile thread holds much of the time.
- The compile thread makes no GX2 call. Some GX2 calls (`GX2Invalidate`'s
  GPU half, GX2R frees) write into the command stream the main thread is
  filling; two of them on the compile thread froze the app. It flushes its
  CPU cache with `DCFlushRange` and hands shaders to the main thread, which
  invalidates them for the GPU and frees CafeGLSL's copies.

### Shader store

`vm_shader_compiler_start()` takes a store path (`vm_test` uses
`sd:/wiiu/vm/shader_store.bin`). Before reporting ready, the compile thread
reads it and rebuilds its shaders, which the main thread inserts into the
table before handing out any request; shaders compiled afterwards are
appended. The header holds the TEV generator, blob and CafeGLSL versions:
another version replaces the file and recompiles its shader IDs, and a
cut-short tail is cut off. Measured on a Wii U: 58 shaders load in 55-59 ms
when the card is warm and about 550 ms on a cold start, against about
3.5 s to compile them.

### 2D drawing

`tucuxi_ui` is for menus. Describe a picture with `vm_canvas_*` once for each
screen, in units of your choice, then draw it with `vm_canvas_gx2_draw()`
between WHBGfx's begin and finish calls. Its portable parts (`canvas.c`,
`font.c`, `ttf.c`, `png.c`) also build on the host:
`tools/wiiuprogs/launcher/tests` tests them and draws previews. See ADR 0018.

## Conventions

- Public headers go in `include/vm/`, sources in `source/`, following
  `cpu/include/wii/` and `gxToGx2/include/gx/`. The `vm/` directory keeps
  names such as `memory.h` from clashing with the system or `wii/` headers.
- Public names use the `vm_` prefix (`vm_memory_init`, `VM_MEM1_VA`), so it is
  clear they are Wii U host code and not the portable `wii_` VM.
- Everything else in `docs/code-standards.md` applies: Doxygen on public
  symbols, `#pragma once`, `bool` returns for fallible operations.
- `tucuxi_wii` lists the same `cpu/src` files as the host `wii_cpu` target in
  `cpu/CMakeLists.txt`. A new VM source file goes in both lists.
- When moving code here from a program, move it unchanged first and change
  behaviour in a separate commit.
