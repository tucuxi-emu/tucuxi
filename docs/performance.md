# Known slow spots

What slows guest programs down on a Wii U, by area of the code. Speed is not a
release of its own: **when a feature or fix takes you into one of these areas,
read its section first and shape the new code so that the improvement fits, or
make it in the same pull request as a commit of its own.** That avoids writing
the same code twice. Tick an item off here when it is done.

From a review of the code on 2026-12-22 (0.4.0) with the `vm_test.txt` and
`vm_profile.txt` of 11 programs. Causes were found by reading the code. Gains
are estimates, as shares of the guest's core (core 1); they overlap, so they do
not add up. Measure on a Wii U before and after.

Some reports are older than the GX decoder's reuse of draw state and vertex
formats: Terri-Fried, Flapwii Bird, ASCII Odyssey and 240p Test Suite may be
faster now.

## 3D shapes

Files: `cpu/include/wii/pipe.h`, `cpu/src/recomp_mem.c`, `cpu/src/gpu.c`,
`gxToGx2/src/draw/packet.c`, `gxToGx2/src/decode/`,
`gxToGx2/src/render/gx2_renderer.c`, `lib/source/gx_worker.c`.

- [ ] **Guest writes to the GX pipe** miss the block's RAM table and call C,
      with the register cache flushed around it. The profiler counts them as
      native. ClassiCube's vertex loop takes about 1,000 cycles a vertex.
      Append inside the block instead. ClassiCube's world and Wii Static
      15-20%, Terri-Fried and Flapwii Bird 6-8%.
- [x] **The worker's path for a vertex**: draws with float positions and texture
      coordinates and RGBA8 colours, unlit, take one direct loop
      (`gx/vertex_loop.h`), 8 times as fast on a PC. Before, ClassiCube took 1.16 us
      a vertex on a Wii U.
- [x] **Arrays, integers and generated coordinates** (`gx/vertex_batch.h`): WiiWare
      titles index arrays of floats and 16-bit integers, and one makes up to eight
      coordinates a vertex, most from the normal and normalized. 2.8 us a vertex on
      a Wii U before. On a Mac 117 ns became 23 with six coordinates, and 48 became
      12 with one; on a Wii U 3.28 us became 0.89 (WPCE). It also takes Wii Static's coordinate whose
      source is not in the vertex. Lit draws, a second colour, tangents and texture
      matrices for each vertex still take the general path: `general_vertices` in a
      report counts them.
- [x] **The ring to the worker** stays at 256 KiB (`VM_GX_RING_SIZE`). With the
      direct vertex loop the guest no longer waits for room in ClassiCube's world
      (79,993 waits before, none now), and 1 MiB made no difference.
- [ ] **Handing commands to the worker** takes the guest about 14% of the time in
      ClassiCube's world. The "gx" time is about 8 ms per MB of commands, and was
      3.3 while the worker was slower. Ruled out on a Wii U: the ring's size (1 MiB
      or 256 KiB), and waking the worker (1.5 us each, 0.6% of the "gx" time;
      pieces of 32 KiB instead of 4 KiB did not change the time per MB). What is
      left is mostly the copy into the ring, not timed yet. Time it, or let the
      guest write into the ring so that there is no copy.
- [x] **A finished frame was copied** at publish: 70 ms a frame in ClassiCube's
      world. The buffers now change hands (`wii_gpu_exchange_frame()`).
- [ ] **It is then copied again** by `gx2_renderer_upload`, now as one block with
      8-bit colours. Up to 115 ms a frame on the guest's core in WPCE, which has
      about 8 MB of vertices and coordinates: probably the largest single cost
      there. Let the GPU read the frame in place.
- [ ] **Waiting for draw done** switches threads: 240p Test Suite waits after
      each of 1.4 million quads, 26 us each for 11 us of decoding. Poll briefly
      before `OSWaitEvent`. About 10% there.

## Textures

Files: `gxToGx2/src/draw/frame_textures.c`, `gxToGx2/src/decode/texture.c`.

- [x] **After `GX_InvalidateTexAll` every image in use was hashed in full** once a
      frame, on the guest's core: 15 ms a frame in Tetwiis, 42 in Hexaswiiper, 98
      in FCE Ultra RX. Now `dcbf`, `dcbst` and device writes note their 4 KiB page
      (`wii_mem_note_write()`), and only images on a noted page are hashed. Plain
      stores are not noted, so each image is still hashed at every 16th check, in
      case a program does not flush. On the host FCE Ultra RX's menu went from
      1.5 ms to 0.07 ms a frame. On a Wii U (2026-12-27) the time in this step
      fell to 2 ms a frame there, 5 in Tetwiis and 8 in Hexaswiiper, and their
      speeds rose from 12 to 74%, 49 to 55% and 45 to 58%.
      `WII_GX_TEXTURES=full` hashes them all, to compare how many are decoded.
- [x] **An image that passed that 16th check** did not get a full wait before the
      next: it waited 16 less its slot's number (modulo 16), so an image in slot 15
      was read every frame. A disc title keeps a 2 MB picture there: 18 ms a frame
      on a Wii U (2026-12-30), 43% of the time. On the host the same 1,508 frames
      now read 3,098 images instead of 9,638. On a Wii U the time in this step fell
      to 3.5 ms a frame, and the same scenes went from 40 to 70% and from 40 to 50%.
- [ ] That check still reads a large image whole, about 8 ms each on a Wii U. Read a
      part at each check instead.
- [x] **A quad without a size** still had its texture read: FCE Ultra RX draws a
      space with a 0 x 0 texture, which the registers describe as 1024 x 1024
      (4 MB). Such shapes are left out (`has_no_size()`).
- [x] **A loaded palette threw out every image that read one from that place**, so
      a WiiWare title that keeps all its palettes in one place decoded its
      pictures again every frame: 15% of the time on a Wii U (2026-12-28). Images
      are now found by the palette's colours (`gx/palettes.h`). On the host its
      first 1,032 frames decode 558 images (5 MB) instead of 1,572 (209 MB).
- [ ] A changed image is decoded by a loop per format. Upload simple formats as
      they are instead.

## Drawing on the graphics chip

To see where one picture's time goes, save it with `frame_dump` (see
[configuration.md](configuration.md#the-debug-section)): `tools/frame_dump.py`
lists what each draw takes on the processor and on the chip, and which draws
change nothing.

Files: `gxToGx2/src/render/gx2_renderer.c`, `lib/source/display.c`.

A guest that is told to publish while both slots are full waits, and it shows as
"publish". The screen changes only at a retrace, so a picture that takes the chip
18 ms is shown for two, and the guest gets 30 pictures a second at most. `gpu_ms` in
the windows of `vm_profile.txt` is the time for a refresh, both screens together.

- [ ] Pictures took up to 58 ms in one disc game's menu (15 pictures a second) and 57
      and 28 ms in two other programs; OpenHCL 7. It is not the number of draws: a
      game with 600 a picture needs 12 ms, the menu has 368.
- [x] Tried without a gain: textures of 64x64 and more in tiles instead of rows. The
      same menu took 58.4 ms with either, so the change was not kept.
- [x] **Integer pixel shaders.** The time goes by the pixels covered and the cost of
      each. GX's colour maths was done in integers, and the chip does one integer
      multiply, shift or conversion at a time where it does four or five float
      operations. The shaders use floats now, which hold every number involved
      exactly. The slowest picture of the same game went from 58.4 to 46.8 ms, its
      golf game from 15.1 to 12.6 ms, and a WiiWare game's level, which took up to
      11.8 ms, is steady at 5.9 ms.
- [ ] **Every picture is drawn twice**, for the TV and the GamePad, and as large as
      each screen. That menu covers the screen 5 to 11 times (`gx fill` of
      `run_guest`), so it is the size that counts. Draw it once, at a size of our own,
      and let the chip scale it for both. It halves the time the guest's core spends
      on drawing too, 36% in that WiiWare game.

## Text and menu pictures (the XFB)

Files: `lib/source/display.c`, `cpu/src/vi.c`.

- [x] `wii_vi_convert` read guest memory a byte at a time and took half of the
      about 54 ms a picture cost the guest's core. It copies a line at a time now.
- [ ] `present_xfb` takes the other half: a copy by the CPU for each screen.
      Let the GPU scale one picture.
- [ ] Both are repeated at every retrace even when nothing changed. Compare lines
      and keep those that are the same. Core 2 is mostly free for this work.

SnakeWii 60%, ClassiCube's menus over 65%, BetterPii 25%.

## Recompiler

Files: `cpu/src/recomp.c`, `cpu/src/recomp_emit.c`, `cpu/src/recomp_mem.c`.

Hot blocks take 6 to 7 host instructions for one guest instruction.

- [ ] **Every block counts its runs**: 4 instructions used only by the reports.
      Emit them only when asked. Doom 8%, Flapwii Bird 7%. The counter is also
      32 bits wide and wraps: BetterPii ran `divw` 5.7 billion times, not the
      1.4 billion reported.
- [ ] **`divw` and `divwu`** call C, where `divw` is a 64-bit division. Neither
      traps, so the host's instruction can run with the interpreter's results
      for division by zero and overflow. BetterPii about twice as fast, Doom 2%.
- [x] **Cache and ordering instructions** (`dcbi`, `dcbt`, `sync`, ...) emit
      nothing.
- [ ] **`dcbf` and `dcbst`** still call C, a short function that marks the page
      for GX. It could be a store in the block. With the ones above: GRRLIB
      Examples 9%, Doom 5%.
- [ ] **`psq_l` and `psq_st` of integers or in the locked cache** call C, a
      short function. Inline them if a WiiWare title still spends much there.
- [ ] **`cror`, `crnor` and `mcrf`** can work on the guest's CR in the block.
      ASCII Odyssey 4%.
- [ ] **Loops** that branch to their own start reload and store every register
      each time round. Keep them in host registers. Doom 9-21%.
- [ ] **RAM accesses** take 6 instructions. Translate a base register once per
      block (medium), or map guest RAM at a fixed offset (large, risky). Doom
      8-23%.
- [ ] **Compares** take 7 instructions; storing CR fields apart makes it 3.
      Flapwii Bird 6-9%.
- [ ] **`mtmsr`, `mfmsr` and the SPR moves other than XER, LR and CTR** call C, and `mtmsr` ends the chain.
      240p Test Suite about 10%, SnakeWii 5%. Mind interrupt timing.
- [ ] **Blocks with floating point check `MSR[FP]`**: 3 instructions each time
      they run. A chain could check once, as only its end can change MSR.
- [ ] **`lmw` and `stmw`** look up memory for each register.

## Devices, sound and network

Files: `cpu/src/ios.c`, `cpu/src/net.c`, `lib/include/vm/machine.h`,
`lib/source/audio.c`.

- [ ] `net_retry_waits` calls `recv` on every open stream each guest
      millisecond, even when no request waits. ClassiCube about 5%.
- [x] A write to the DSP's mailbox (`CC005002` in a profile) runs the AX mixer for
      3 ms of sound. The library sends all 96 of its voices each time, with 0 to 5
      playing, and every block was read and written back a halfword at a time
      through `wii_mem_read` and `wii_mem_write`: 16% of a disc title, 10% of a
      WiiWare title. Stopped voices are now passed over and the rest is copied
      straight from RAM: 58 to 10 us and 52 to 1.3 us for a list on a Mac. On a
      Wii U it fell from 15.9% to 2.3% of the disc title's time; the same scene
      went from 70% to 84% of full speed. Scenes that wait for a free frame
      gained little.
- [ ] Any MMIO access or change of MSR[RI] forces a full device tick. Reads of
      CP, PE and PI cannot give it work. 240p Test Suite 3%.
- [ ] The Wii Remote is polled every 256 dispatches, up to 1,400 times a second.
      Poll by time, or on core 2.
- [ ] A guest that is too slow runs in slow motion: the timebase advances once
      per 8 instructions (`WII_CPU_INSTRUCTIONS_PER_TICK`). At 4, a program that
      follows the clock would drop frames instead. Near 1 there were alarm
      storms, so this needs testing for each program.
- [ ] Dropped sound (SnakeWii, ASCII Odyssey) is probably not a matter of speed
      but of opening the HOME Menu or leaving. Log when it happens.

## Not worth work now

Interpreter fallbacks (0.1% at most), the dispatcher, caching FPRs, shader
compilation (on core 2), and "publish" in OpenHCL, which is mostly waiting for
the next retrace at full speed.
