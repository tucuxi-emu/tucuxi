# codegen_probe

Answers the hardware question behind ADR 0008: can a Tucuxi app generate
PowerPC code at run time and execute it from the Wii U's codegen area?

The probe:

1. obtains the area with `OSGetCodegenVirtAddrRange`;
2. reports the area size, the codegen core and the current core;
3. copies two instructions (`addi r3, r3, 1; blr`) with `OSCodegenCopy`,
   falling back to an explicit `CODEGEN_RW_` write and `CODEGEN_R_X` switch;
4. invalidates the instruction cache and calls the result with 41, expecting
   42;
5. writes `codegen_probe.txt` to the SD card before the call and after it, so
   a crash still says how far it got.

It uses only documented coreinit calls and does not install exception handlers
or execute privileged instructions. If the app's `cos.xml` (or the Aroma
equivalent) does not grant codegen, the area is zero-sized and the report says
so; that is itself the answer the ADR needs.

## Build and run

```sh
tools/wiiuprogs/codegen_probe/build.sh
```

Copy `build/codegen_probe.wuhb` to the SD card and launch it with Aroma. The
console shows a summary and `sd:/codegen_probe.txt` holds the same values.
Status meanings:

| Status | Meaning |
|---|---|
| 0 | generated code ran and returned 42 |
| 1 | no codegen area for this app |
| 2 | could not switch the area to writable |
| 3 | could not switch the area back to executable |
| 4 | generated code ran but returned something other than 42 |

Paste the report into `docs/decisions/0008-same-isa-block-recompiler.md` (or
the pull request) along with the firmware and Aroma versions.

## Hardware result (2026-12-14)

On a retail Wii U under Aroma the probe reported:

```
current core: 1
codegen core: 1
area: 01800000+02000000
copy: ok=0 direct=1 rx=1
call: made=1 result=42
status: 0
```

The area is 32 MiB at `0x01800000` and belongs to core 1, the core the app
runs on. `OSCodegenCopy` returned false, but the explicit RW write and RX
switch worked, and the generated function returned 42. The recompiler should
use that path; the `OSCodegenCopy` failure is a separate question.
