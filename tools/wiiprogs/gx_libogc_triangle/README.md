# gx_libogc_triangle — libogc GX path fixture

A Wii executable that calls `GX_Init` and draws one unlit, vertex-coloured
triangle through the normal libogc GX API, then exits with `sc`. It does no
VIDEO setup, so it isolates the GX device path from VI and framebuffer
allocation. It is the libogc counterpart of `gx_raw_triangle`.

## Build

```sh
./build.sh
```

Outputs `gx_libogc_triangle.dol` and `.elf` in this directory.

## Host check

```sh
../../../cpu/build/run_guest gx_libogc_triangle.dol 20000000
```

Status: this fixture does not yet complete on the host VM. `GX_Init`
completes and its command stream decodes; `main` then stops at the first
paired-single arithmetic instruction (`ps_merge01` in `ps_guMtxIdentity`),
which the interpreter does not implement yet. An unimplemented instruction
raises a program exception, and libogc's panic handler then loops in its
reset callbacks, which re-send GX state. Use `WII_TRACE`, `WII_TRACE_IGNORE`,
`WII_TRACE_CALLS`, `WII_WATCH`, `WII_WATCH_GPR` and `WII_BREAK` with
`run_guest` to investigate. A useful first stop is libogc's default exception
handler, `PPCExcptDefaultHandler` (look it up with `llvm-nm` on the `.elf`):
`WII_BREAK` there reports the faulting SRR0/DAR/DSISR.
