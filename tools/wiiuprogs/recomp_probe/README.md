# recomp_probe

The first executable check of the M2 recompiler emitter (ADR 0008 stage c).

The program:

1. builds a hand-encoded guest block (`addi`, `lis`, `ori`, `mulli`,
   `rlwinm`, `add`, `blr`) in guest memory;
2. discovers it with `wii_recomp_discover` and emits it with
   `wii_recomp_emit_block`;
3. puts the emitted words in the Wii U codegen area (`vm_codegen`), switches
   the area to executable, and calls it with a real `wii_cpu`;
4. runs the same block through the interpreter from the same initial state and
   compares all 32 GPRs, plus the expected values and the guest PC.

A report is written to `sd:/recomp_probe.txt` before the generated call and
after it, so a crash still says how far it got.

## Status values

| Status | Meaning |
|---|---|
| 0 | emitted block matched the interpreter and all expected values |
| 1 | guest memory setup failed |
| 2 | block discovery did not end at `blr` |
| 3 | the emitter rejected the block |
| 4 | no codegen area available |
| 5 | no space in the codegen area |
| 6 | could not switch the area to executable |
| 7 | the interpreter did not halt with `sc` |
| 8 | calling the generated block (report written before the call) |
| 9 | GPR mismatch, wrong expected value, or wrong guest PC |

## Build and run

```sh
tools/wiiuprogs/recomp_probe/build.sh
```

Copy `build/recomp_probe.wuhb` to `sd:/wiiu/apps/` and launch it with Aroma.
Read `sd:/recomp_probe.txt`.

This probe and the emitter are deliberately small: only the non-record
integer ALU set, `b`, `bl` and `blr` are supported. Memory, compares, CR
updates and floating point still go to the interpreter (ADR 0008 stages d–f).

## Hardware result (2026-12-14)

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
expected guest PC and passed every expected value. Stage (c) of ADR 0008 is
verified beyond the host-test interpreter.
