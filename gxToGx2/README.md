# gxToGx2

GX-to-GX2 translation layer for WiiToWiiU.

Status: research, no renderer code yet.

The canonical design and phased plan lives in the parent repository:

- `docs/phase4-gx2.md` (project documentation)
- <https://github.com/tucuxi-emu/tucuxi/src/branch/main/docs/phase4-gx2.md>

## Responsibility

This module owns:

- GX FIFO and display-list capture;
- GX CP/XF/BP state decoding;
- vertex descriptor and attribute conversion;
- TEV-to-Latte pixel shader lowering;
- GX texture/palette conversion and caching;
- GX2 draw and render-state emission;
- EFB-to-scan-buffer presentation.

It does not own the guest CPU, IOS, or the virtual memory implementation. It
consumes immutable snapshots from the VM and runs its GX2 context on the
renderer core described in `docs/decisions/0002-core-allocation.md`.

## First milestone

Capture a libogc GX triangle, normalize the command stream, and replay it
through GX2 with a fixed vertex/pixel shader. No retail content or generic TEV
support is required for that milestone.
