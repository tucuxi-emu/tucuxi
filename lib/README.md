# lib — shared Wii U host code

The vm-test application is bit complicated for my liking. When I designed the
tools directory I did not intend on super complicated applications so this is
going to decouple that complexity.

`tools/` is for small, self-contained programs and scripts. Code that a Wii U
VM host needs, and that more than one program could reuse, lives here as a
library instead of inside a program's `source/` directory. `vm_test` is the
first user.

## Contents

| Path | What |
|---|---|
| `include/vm/memory.h` | `vm_memory`: guest MEM1/MEM2, mapped at `0xA0000000`/`0xA2000000` with `OSAllocVirtAddr` + `OSMapMemory`, or flat heap buffers if the mapping is refused |
| `include/vm/perf.h` | `vm_perf`: interpreter MIPS, guest frame rate and busy time, as a run summary and two-second interval reports |
| `include/vm/wpad.h` | `vm_wpad_*`: the padscore backend that feeds connected Wii Remotes into the guest's `wii_wpad` model |
| `source/*.c` | The implementations, one per header |
| `CMakeLists.txt` | The `tucuxi_vm` static library target |

## Using it

The library calls coreinit, so it builds only with the wut toolchain (the
devkitPro container); it is not part of the host build or `tools/check.sh`.
From a program's `CMakeLists.txt`:

```cmake
if(NOT DEFINED LIB_DIR)
	set(LIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../lib")
endif()
add_subdirectory(${LIB_DIR} ${CMAKE_CURRENT_BINARY_DIR}/lib)
target_link_libraries(${PROJECT_NAME} PRIVATE tucuxi_vm)
```

Then `#include "vm/memory.h"`. The target adds `lib/include` to the program's
include path along with `cpu/include`, since the `vm/` headers use the
portable VM's `wii/` types (override its location with `CPU_DIR`).

## Conventions

- Public headers go in `include/vm/`, sources in `source/`, following
  `cpu/include/wii/` and `gxToGx2/include/gx/`. The `vm/` directory keeps
  names such as `memory.h` from clashing with the system or `wii/` headers.
- Public names use the `vm_` prefix (`vm_memory_init`, `VM_MEM1_VA`), so it is
  clear they are Wii U host code and not the portable `wii_` VM.
- Everything else in `docs/code-standards.md` applies: Doxygen on public
  symbols, `#pragma once`, `bool` returns for fallible operations.
- When moving code here from a program, move it unchanged first and change
  behaviour in a separate commit.
