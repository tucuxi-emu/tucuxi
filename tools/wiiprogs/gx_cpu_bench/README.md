# gx_cpu_bench — CPU speed benchmark

Runs 600 frames. Each frame does a fixed batch of integer (table CRC32), single
and double floating point (matrix multiplies, polynomials, a series) and memory
work (memcpy, insertion sort), then draws a progress bar and a spinning
triangle through libogc GX and waits in `GX_DrawDone`. No libm.

A frame costs about 527,000 guest instructions, so the guest reaches 60 fps
only if it runs at about 32 MIPS or faster. On the Wii U,
`vm_test` shows one guest frame per refresh and writes a `perf` line to
`sd:/vm_test.txt` with the guest's MIPS and frame rate. The
recompiler reached 22.4 MIPS and 42 fps on 2026-12-16 and 21.86 MIPS in 0.2.1, the
last measurement; the interpreter runs at 3.98 MIPS.

Results in guest memory:

| Address | Value |
|---|---|
| `0x80001000` | frames completed (600 = `0x258`) |
| `0x80001004` | checksum of all the work: `0xB5FEFF78` on a correct CPU |

The checksum must match between the host and the Wii U; a difference means an
instruction behaves differently on the two.

## Build and host check

```sh
./build.sh
../../../cpu/build/run_guest gx_cpu_bench.dol 4000000000 0x80001000
```

Expected: `halt: sc after 316226587 instructions`, `gx frame completed=600`,
`mem[0x80001004] = 0xB5FEFF78`. The first host runs found two interpreter
gaps, `eqv`/`orc` and the floating-point update and indexed load/store forms.
