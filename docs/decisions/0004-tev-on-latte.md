# ADR 0004 — TEV on Latte: how GX pixel pipelines become GX2 shaders

Date: 2026-12-13
Status: accepted (2026-12-14), after the measurements below; implemented. The
text below describes the project before that work. The generator is now
`gxToGx2/src/shader/tev_glsl.c`, compiled shaders are kept on the SD card, and GX2
runs on core 1 ([ADR 0007](0007-guest-on-core-2.md)).

## Context

GX shades pixels with TEV, a fixed-function combiner of up to 16 stages. Each
stage computes `d + lerp(a, b, c)` with bias and scale, or a compare op, for
colour and alpha separately. The inputs are picked from colour registers, konst
colours, the rasterized colour and a texture sample. Alpha test, fog, swap
tables and indirect texturing come on top. gxToGx2 now shadows all of this
state (`gx/bp_state.h`): stage count, combiners, orders, konst selects, swap
tables, TEV registers, texture maps, blend, depth and alpha compare.

The Wii U's GPU (Latte, an R700-family part) has no TEV. GX2 draws only with
shader programs in Latte microcode. The Cafe OS runtime has no shader compiler.
Retail games ship microcode made offline with the SDK's tools. Today the
project uses one hand-written shader: `pos_col_shader.vsh`/`.psh` in
`tools/wiiuprogs/gx2_triangle`, assembled offline into `content/pos_col_shader.gsh`
with decaf-emu's `latte-assembler`
(`latte-assembler assemble --vsh=... --psh=... out.gsh`). The `.gsh` is a GFD
container: shader register values (`SQ_PGM_RESOURCES_PS`, `SPI_PS_IN_CONTROL`,
...) plus the program.

A game's TEV configurations are not known ahead of time. Even simple homebrew
switches stage counts and inputs between draws. Whatever we choose has to
produce a working pixel shader for a TEV state that was first seen at run time,
and for the vertex side (texgen, lighting) later.

Constraints from earlier decisions: one GX2 owner on core 2 (ADR 0002); fail
visibly with a diagnostic shader, never silently; keep the translation logic
host-testable.

## Options

### 1. A small set of precompiled shaders, configured by uniforms (uber-shader)

Write one shader (or a few, by stage count) offline that runs up to 16 TEV
stages. Every stage reads its selectors, bias, scale and konst values from
uniform registers. Input selection uses one-hot weights or relative constant
addressing, and the stages are unrolled behind a stage-count test. The
texture used by stage n is bound to sampler n.

- For: no runtime compiler; one assembly or offline-compile step; no
  compile-time stutter; the shader binary is fixed, testable and reviewable.
- Against: the most expensive per pixel. A 16-stage unrolled stage costs tens
  of ALU slots even when the game uses one stage. Integer TEV semantics (8-bit
  wrap, 10-bit signed registers, compare modes) cost more again in branch-free
  form. Writing and maintaining it in Latte assembly by hand is hard, and
  indirect texturing and the compare modes push it further. Alpha test needs
  `KILL`, and early-z is lost for every draw.

### 2. Runtime generation of Latte microcode

Lower the normalized TEV state to a small IR and emit Latte CF/ALU/TEX clauses
and the GX2 register block directly, in our own C code. Shaders are
specialized (straight-line, only the active stages) and cached by a hash of
the state.

- For: the fastest shaders; no external dependency; deterministic and small;
  the emitter is pure C and its output can be checked on the host by
  disassembling it (decaf's disassembler) and replaying it in Cemu.
- Against: we would own a code generator for an undocumented VLIW ISA: ALU
  slot bundling, literal constants, clause limits, register and GPR budget,
  export rules. Microcode bugs show up as GPU hangs on hardware. That is a
  large amount of work before the first textured pixel. Every TEV feature
  needs hand lowering.

### 3. Runtime GLSL generation, compiled on the console with CafeGLSL

Generate a GLSL fragment (and later vertex) shader for each normalized state,
the way Dolphin's `PixelShaderGen` does, and compile it with CafeGLSL. CafeGLSL
is a GLSL compiler for GX2 built on Mesa's GLSL front end and r600 back end.
It ships as a devkitPro portlib for runtime use on the Wii U
(`CompilePixelShader`, `CompileShaderPair`, returning `GX2PixelShader`) and as
a desktop CLI that writes `.gsh`. The original Mesa code keeps Mesa's licence;
the fork's additions are MIT. Cache results by state hash in memory and,
optionally, as `.gsh` files on the SD card across runs.

- For: specialized, fast shaders without owning a microcode back end. The
  generator emits text, which can be fully tested on the host: compare against
  golden GLSL, and compile with the desktop CafeGLSL CLI in CI to catch
  invalid output before it reaches hardware. Dolphin's generator is a proven
  reference for TEV semantics in GLSL. Texgen and lighting can follow the same
  path.
- Against: a large dependency (Mesa) linked into the app, which grows the
  binary. Compile time on Espresso is unknown and is likely to stutter the
  first time a state appears, so compiles need to run off the GX2 thread with
  a fallback while they finish. We depend on a third-party compiler's
  correctness and on GX2's single uniform mode per draw (register mode allows
  at most 1024 scalar uniform components).

### 4. Offline permutations only

Generate `.psh` for every TEV state seen in a capture corpus, assemble them
offline and ship them. This works for a fixed demo set, but not for arbitrary
software: unseen states have nothing to draw with. It is useful only as a
persisted cache for option 2 or 3.

## Decision

Use option 3: specialized GLSL generated at run time from the normalized TEV
state, compiled with CafeGLSL on the console and cached by state hash. Keep a
small set of offline-assembled shaders from option 1 as the fallback:

- the existing position/colour shader;
- a single-texture "modulate" shader;
- a magenta diagnostic shader.

A draw whose shader is still compiling, or failed to compile, uses the closest
fallback and is counted, so missing coverage stays visible.

Order of work:

1. A host-only `gx/tev_glsl.h` generator from `gx_bp_state` (and later XF
   texgen state) to GLSL text. It gets golden-text host tests and is checked
   with the desktop CafeGLSL CLI where available.
2. A prototype on hardware: link CafeGLSL into `vm_test`, compile one
   generated shader, and measure the compile time and binary growth. This
   measurement is the acceptance gate for this ADR.
3. An asynchronous compile queue and cache on core 2, plus the fallback
   shaders.

If the prototype shows compile times or memory that cannot be used, fall back
to option 2. In that case, the IR and the host tests from step 1 carry over,
and only the back end changes.

## Measurements (2026-12-14)

Step 2 of the order above (the acceptance gate), measured on a retail Wii U
with `vm_test` (issue #3). The TEV generator does not exist yet, so the
shaders are stand-ins of the right shape: TEV-like chains of textured stages
with a std140 uniform block, written as GLSL 3.30
(`tools/wiiuprogs/vm_test/source/shader_bench.c`). They compile through the
real pipeline: the shader table, the compile thread on the main core below
the main thread's priority (ADR 0007), and back.

CafeGLSL 1.0.0-rc1 (it reports v0.3.0), static library, from the build
image (`tools/container`), every shader in uniform block mode:

| | Time |
|---|---|
| `InitGLSLCompiler` | 38 ms |
| Trivial pixel shader, GLSL 3.30 / 4.50 with bindings | 3.1 / 4.1 ms |
| 1 TEV stage | 3.6 ms |
| 2 stages | 6.1 ms |
| 4 stages | 10.7 ms |
| 8 stages | 20.5 ms |
| 50 shaders, 1-16 stages, back to back | 1,130 ms |

Compile time is about 1.3 ms plus 2.3 ms per stage, stable to a few percent
over three runs. Both GLSL 3.30 and 4.50 with explicit bindings compile.

- **Binary size:** CafeGLSL adds about 12.6 MB of code and data to an app
  (`vm_test`: 4.3 MB text, 8.4 MB data; a 3.0 MB `.wuhb`).
- **Memory:** about 4 MB of heap for the compiler with 14 or 50 shaders, so
  nearly all of it is the compiler's own state.
- **Interference:** during 1.1 s of continuous compiling, none of the 69
  refreshes was late (longest gap 16.9 ms, one refresh), and the guest on
  core 2 ran at its usual speed with identical results. The one stall seen
  in testing was the main thread writing a file to the SD card (500 ms), not
  compiling: SD access must stay off the main thread, so the shader store's
  reads and writes belong on the compile thread or an I/O thread.

Recommendation: accept option 3. A first-seen shader is ready a few
milliseconds after the frame that needs it (one to three frames for typical
1-4 stage setups), with a fallback meanwhile; a cache of a few hundred
shaders compiles in about a second at boot, or loads from the SD store
without compiling. The binary growth and 4 MB of memory are affordable on
the Wii U. The Latte microcode fallback (option 2) is not needed for
compile time.

## Consequences

- TEV semantics live in one host-testable generator, not in microcode.
- vm_test gains a build dependency on the CafeGLSL portlib. It must be added
  to the pinned devkitPro image, or vendored, and CI without it must still
  build the console-only target.
- The renderer needs per-draw state: texture maps, TEV state hash, blend,
  depth and cull. Frames today carry only clip-space position and colour, so
  the frame format (packet version 3) must grow per-draw state references and
  texture coordinates.
- First-use compile stalls are expected. The cache and fallbacks are what keep
  them from becoming hangs.
- Step 2 was measured on 2026-12-14 (Measurements, below the decision) and
  the ADR accepted on that basis.
