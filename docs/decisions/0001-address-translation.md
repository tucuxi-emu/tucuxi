# ADR 0001 — Address translation for Wii software on Wii U

Date: 2026-12-11
Status: accepted (2026-12-11)

## Context

Wii software expects MEM1 at 0x80000000, MEM2 at 0x90000000 and uncached aliases
at 0xC0000000/0xD0000000. A Cafe OS app cannot map those addresses:
`OSAllocVirtAddr`/`OSMapMemory` are restricted to the app's virtual map window
(0xA0000000–0xDFFFFFFF in the decaf model; hardware value to be confirmed by
`tools/wiiuprogs/cpu_probe`). The app's own code lives at 0x02000000, data at
0x10000000, and 0xC0000000 is already used for RPX import tables.

## Options considered

1. **Map 0x80000000 directly.** Impossible in user mode with the documented API.
   Only viable with a kernel exploit and BAT control; rejected as a dependency.
2. **Static relocation of the guest image.** Rewrite all absolute addresses and
   pointer-like words by a constant. Native speed, but heuristics can silently
   corrupt games, and self-modifying code defeats it.
3. **Segment table + translated execution.** Pack the four guest regions into the
   mappable window and translate every guest access through a per-256 MB base
   table. Costs instructions per access, but is correct by construction and works
   for arbitrary binaries.
4. **Interpreter only.** Correct but far too slow for games.

## Decision

Use option 3. Lay guest memory out as:

| Guest segment | Host base | Size |
|---|---|---|
| 0x8 MEM1 cached | 0xA0000000 | 24 MB |
| 0x9 MEM2 cached | 0xA2000000 | 64 MB |
| 0xC MEM1 uncached | 0xA6000000 | 24 MB |
| 0xD MEM2 uncached | 0xA8000000 | 64 MB |

Translation is `base[(addr >> 28) & 0xF] + (addr & 0x0FFFFFFF)`. Unmapped holes
and MMIO (0xCC000000/0xCD000000) fault and are dispatched by the MMIO handler.

Start with an interpreter to validate the model. Build a PPC→PPC DBT once the
interpreter runs test binaries; static relocation remains an experiment, not the
plan.

The retail probe later confirmed that app threads are user mode and that
0x80000000/0x90000000 cannot be allocated, so this decision stands.

## Consequences

- Every guest memory access in the DBT needs segment-base math; a register
  allocator is required because the guest register file has no spare scratch.
- Uncached aliases share backing pages but not cache attributes. The emulator
  must flush explicitly; `OSMapMemory` cannot express uncached mappings.
- Guest RAM is not physically contiguous; each 128 KB page is mapped separately.
- The probe showed apps cannot program BATs (user mode), so the direct-map
  alternative is closed for the userland design. A kernel exploit would reopen
  it, but that is out of scope.
