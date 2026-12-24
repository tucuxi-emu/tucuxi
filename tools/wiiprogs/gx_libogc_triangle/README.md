# gx_libogc_triangle — libogc GX path fixture

A Wii executable that calls `GX_Init` and draws one unlit, vertex-coloured
triangle through the normal libogc GX API, then exits with `sc`. It does no
VIDEO setup and copies to a static buffer, so it isolates the GX device path from
VI. It is the libogc counterpart of `gx_raw_triangle`.

Note: the fixture never sets up TEV, so it draws with `GX_Init`'s defaults:
one stage in `GX_REPLACE` mode sampling texture map 0, which is unset, with
no texgens and no colour channels (`run_guest` prints this state). On a real
Wii the triangle would take that texture's colour, not its vertex colours.
`gx2_replay` ignores TEV and draws the vertex colours. `vm_test` does so only with
its fallback shader, for a moment; its TEV shader reads the unset texture as black,
so the triangle then turns black. Use `gx_libogc_textured` to check TEV; for this fixture that would need
`GX_SetNumChans(1)` and `GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR)`.

## Build

```sh
./build.sh
```

Outputs `gx_libogc_triangle.dol` and `.elf` in this directory.

## Host check

```sh
../../../cpu/build/run_guest gx_libogc_triangle.dol 20000000
```

Status: the fixture completes on the host VM. `GX_Init` runs, the triangle
is decoded as one primitive with three vertices, `GX_DrawDone` returns once
the pixel engine finish interrupt arrives, and the program exits through `sc`
(about 233,000 instructions). If it regresses, use `WII_TRACE`,
`WII_TRACE_IGNORE`, `WII_TRACE_CALLS`, `WII_WATCH`, `WII_WATCH_GPR` and
`WII_BREAK` with `run_guest`. Two useful stops:

- libogc's default exception handler, `PPCExcptDefaultHandler` (look it up
  with `llvm-nm` on the `.elf`). `WII_BREAK` there reports the faulting
  SRR0/DAR/DSISR.
- `KThreadIdleMain`: if the run ends there, the main thread is asleep waiting
  for an interrupt that never came.
