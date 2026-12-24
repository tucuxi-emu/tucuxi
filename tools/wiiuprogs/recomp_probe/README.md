# recomp_probe

The first executable check of the M2 recompiler emitter (ADR 0009 stage c).

The program runs five small programs:

1. Block A: `addi`, `lis`, `ori`, `mulli`, `rlwinm`, `add`, `blr`.
2. Block B: `cmpwi` followed by `bne`, run with the branch taken and not
   taken.
3. Block C: `stw`, `lwz`, `lbz`, `lhz` and `sth` through guest memory, with
   the GPRs and the touched memory compared with the interpreter.
4. Block D: a 10-iteration sum loop split across three blocks, run through
   `vm_recomp`'s block cache and dispatcher.
5. Block E: a 1,000,000-iteration integer loop, timed through the interpreter
   and the dispatcher to report both MIPS figures.

Each is discovered with `wii_recomp_discover` and emitted with
`wii_recomp_emit_block`; the words go into the Wii U codegen area
(`vm_codegen`), which is switched to executable once for blocks A to C. The same
programs run through the interpreter from the same initial state, and all 32
GPRs plus the CR and the expected guest PC are compared.

A report is written to `sd:/recomp_probe.txt` before the generated call and
after it, so a crash still says how far it got.

## Status values

| Status | Meaning |
|---|---|
| 0 | all blocks matched the interpreter and all expected values |
| 1 | guest memory setup failed |
| 2 | block A discovery/emission failed |
| 3 | the interpreter did not halt with `sc` for block A |
| 4 | block B discovery/emission failed |
| 5 | the interpreter did not halt with `sc` for block B |
| 6 | block C discovery/emission failed |
| 7 | the interpreter did not halt with `sc` for block C |
| 8 | no codegen area available |
| 9 | no space in the codegen area |
| 10 | could not switch the area to executable |
| 11 | calling generated code (report written before the call) |
| 12 | GPR/CR/memory mismatch, wrong expected value, or wrong guest PC |
| 13 | the interpreter failed on block D |
| 14 | `vm_recomp_init` failed |
| 15 | the interpreter failed on block E |
| 16 | `vm_recomp_init` failed for block E |
| 17 | loading block D into guest memory failed |
| 18 | loading block E into guest memory failed |

## Build and run

```sh
tools/wiiuprogs/recomp_probe/build.sh
```

Copy `build/recomp_probe.wuhb` to `sd:/wiiu/apps/` and launch it with Aroma.
Read `sd:/recomp_probe.txt`.

The probe is deliberately small and checks only what the emitter had first. The
emitter now covers far more, including floating point and paired singles, which
[`fp_probe`](../fp_probe/README.md) checks (ADR 0009).

## Previous hardware result (2026-12-14, block A only)

On a retail Wii U under Aroma:

```
area: 01800000+00040000
emitted: 32 words
interp halt: 1
recomp pc: 80006000
mismatches: 0
expected errors: 0
status: 0
```

The emitted block matched the interpreter in all 32 GPRs, returned to the
expected guest PC and passed every expected value. Stage (c) of ADR 0009 is
verified beyond the host-test interpreter.
