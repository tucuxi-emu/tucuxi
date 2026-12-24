# Code standards

These rules apply to everything in the repository. They exist so the code stays
readable years from now, when the person reading it is not the person who wrote
it.

## Principles

1. **Explicit beats clever.** A slightly longer function that a reader can follow
   without a debugger is better than a dense one.
2. **Small units.** One function, one job. If a function needs a comment to
   explain its control flow, split it.
3. **No hidden state.** The CPU, memory and loaders take their state as
   parameters. Globals are limited to test registration and file-local helpers.
4. **Fail loudly, recover gracefully.** The library returns errors; it never
   calls `exit`, `abort` or `assert` on guest input. Tests may assert.
5. **Document the why.** Comments explain intent and invariants, not the syntax
   of the next line.

## Language and portability

- `cpu/` and `gxToGx2/` are C99. The compiler extensions in use are
  GCC's and Clang's byte-swap, `memcpy` and `__atomic` builtins and the `aligned`
  attribute; avoid adding others. The renderer,
  `gxToGx2/src/render/gx2_renderer.c`, also needs wut.
- Wii U programs use C99/C++ where wut requires it; keep C++ to the minimum.
- Do not depend on host `char` signedness, struct padding or unaligned access.
  Use the accessors in `wii/types.h`.
- Guest data is big-endian. Never cast a guest pointer to a host integer type.

## Formatting

- 3 spaces per indent; no tabs.
- 100 column limit.
- Braces on their own line for functions; attached for control statements.
- One declaration per line.
- Pointer star binds to the name: `uint8_t *buffer`.
- Include order: own header, C standard library, project headers. Blank line
  between groups.
- `.editorconfig` and `.clang-format` encode this. Do not reformat unrelated
  code in a change.

## Naming

| Kind | Convention | Example |
|---|---|---|
| Public function | `wii_` prefix, verb phrase | `wii_mem_read` |
| Public type | `wii_` prefix, lowercase | `wii_memory` |
| Enum value | `WII_` prefix, uppercase | `WII_HALT_SC` |
| Macro | `WII_` prefix, uppercase | `WII_MEM1_SIZE` |
| File-local function | `static`, lowercase | `find_ram` |
| File-local variable | `s_` prefix | `s_test_count` |
| Struct field | lowercase, no prefix | `mem1_size` |

The table shows `cpu/`. `gxToGx2/` uses `gx_` and `GX_` instead, and `lib/` uses
`vm_` and `VM_`.

Names describe meaning, not type: `entry_point` is better than `addr2`.

## Headers

- `#pragma once`.
- Public headers live in `cpu/include/wii/` (the portable VM),
  `gxToGx2/include/gx/` (GX translation) or `lib/include/vm/` (Wii U host
  code, `vm_` prefix instead of `wii_`); implementation details stay in
  `src/`.
- A header must be self-contained: include what it uses.
- Do not expose internal structs unless callers need them. `wii_memory`,
  `wii_cpu` and the image info are intentionally public.
- Every public header starts with a Doxygen `@file` block and a short statement
  of purpose.

## Doxygen

Every public symbol gets documentation. The minimum:

```c
/**
 * @brief Read a big-endian value from guest memory.
 *
 * @param memory   Guest address space.
 * @param address  Guest virtual address.
 * @param size     Access size in bytes (1, 2 or 4).
 * @param[out] value Receives the value in host order.
 *
 * @return true on success, false if the address is unmapped or size invalid.
 */
bool
wii_mem_read(wii_memory *memory, uint32_t address, unsigned size, uint32_t *value);
```

Rules:

- `@brief` on every public function, type and macro group.
- `@param` for every parameter, `@param[out]` for outputs.
- `@return` for non-void functions; document failure conditions.
- `@note` for invariants, ownership and endianness.
- File-level `@file` block at the top of public headers and non-obvious sources.
- Group related declarations with `@defgroup` / `@ingroup` when a module grows.
- Document *why* a field exists, not just its width.

Generate the HTML with:

```sh
doxygen Doxyfile
```

Output goes to `docs/doxygen/` (ignored by git). Warnings are treated as review
items, not noise.

## Error handling

- Fallible operations return `bool`; callers must check.
- Loaders take an optional `char *error, size_t error_size` buffer and fill a
  human-readable reason on failure.
- No partial state on failure where it can be avoided: validate before copying.
- The interpreter halts with a typed reason (`wii_halt_reason`) and keeps the
  last instruction for diagnosis.
- Never ignore a return value that indicates a fault; the compiler flags some of
  these, the reviewer catches the rest.

## Memory ownership

- Memory objects do not own their backing buffers; the caller does.
- Loaders copy into guest memory; they never retain pointers into the input.
- No allocation inside the CPU step loop; keep the hot path allocation-free.

## Tests

- Every new opcode, loader rule or memory-map rule gets a host test.
- Tests are deterministic and do not depend on wall-clock time or the network.
- Test names say what is being proven: `cpu_counted_loop`, not `test3`.
- A bug fix starts with a failing test when practical.
- Guest fixtures are built by `cpu/tests/guest/build.sh`; generated binaries are
  not committed.

## Commits

- Imperative subject, <= 72 characters, scoped: `cpu: add paired-single loads`.
- Body explains why and notes verification commands.
- One logical change per commit; refactors separate from behaviour.
- AI assistance is disclosed: end the body with a line such as
  `AI-assisted: interpreter fix and tests.` Do not hide it in the subject.
- Do not commit generated build output, `docs/doxygen/`, guest binaries, or
  console-unique keys.

## Bookkeeping

Keep these files current in the same commit as the change:

- `docs/progress.json` — status of every area and item; the single source of
  truth for the progress report.
- `docs/progress.md` — regenerated with
  `python3 tools/progress.py --markdown > docs/progress.md`.
- `docs/phase*.md` — scope and status of the phase being worked on.
- `docs/decisions/` — one ADR per non-obvious architectural decision.
- `CHANGELOG.md` — user-visible changes, grouped under Unreleased.

A change that adds a capability but leaves the progress entry at `todo` is
incomplete.

## Review checklist

- [ ] `tools/check.sh` passes.
- [ ] Builds with `-Wall -Wextra -Werror`.
- [ ] Tests pass, and new behaviour has a test.
- [ ] Public symbols have Doxygen comments.
- [ ] No guest pointer cast to a host type; endianness handled.
- [ ] Errors are returned, not swallowed.
- [ ] Progress and phase docs updated.
- [ ] Commit message explains why and discloses AI assistance.
