# rel_probe — REL module loader fixture

Links a Nintendo REL module guest-side, then calls into it, under `run_guest`.

The module (`module/module.c`) is a freestanding PowerPC image linked at
address 0 with `--emit-relocs`. `generate.sh` builds it with devkitPPC and
packs it with `tools/relbuild.py`: the allocated sections keep their relative
distances in the REL file, and the ELF relocations become REL relocation
records (a 202 section switch per patched section, delta-coded offsets, and a
203 stop). The module has two absolute pointers in `.data` (a function and a
string), which produce `R_PPC_ADDR32` records, and every absolute load in
`.text` produces `R_PPC_ADDR16_HA`/`_LO` records.

The probe copies the REL to a 32-byte aligned buffer and links it with
`source/rel_link.c`, a minimal OSLink: section addresses are base + the file
offset in the section table (masking the executable bit), self relocations
resolve through that table, and the image is flushed to memory before
`_prolog()` is called. `_prolog()` checks that its function pointer and string
pointer were relocated and returns `0x600D1003` when both work.

Build and run from the repository root:

```sh
tools/wiiprogs/rel_probe/build.sh
cpu/build/run_guest tools/wiiprogs/rel_probe/rel_probe.dol 200000 0x80001000
```

The runner should print `halt: sc` and these words:

- `mem[0x80001000] = 0x00000000` — the link succeeded
- `mem[0x80001004] = 0x600D1003` — `_prolog()` saw both relocated pointers
- `mem[0x80001008] = 0x00000004` — dummy plus three sections
- `mem[0x8000100C] = 0x00000009` — nine relocation records

The fixture covers self-contained modules (what most homebrew and many game
modules need first). Imports, exports by name, module lists and `OSLinkFixed`
are not implemented; a relocation against another module fails the link with
`REL_LINK_BAD_IMPORT`.
