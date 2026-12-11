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

Status: this fixture does not yet complete on the host VM. `GX_Init` now
runs and its command stream decodes, but the guest then re-sends GX state in
a loop instead of reaching the triangle. Use `WII_TRACE`, `WII_TRACE_IGNORE`,
`WII_TRACE_CALLS` and `WII_WATCH` with `run_guest` to investigate.
