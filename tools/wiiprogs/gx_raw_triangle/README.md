# gx_raw_triangle — GX capture fixture

A minimal Wii executable that writes a hand-built CP/VAT/triangle command
stream to the GX write-gather pipe. It intentionally does not call `GX_Init`;
the host VM can validate capture and the FIFO/CP decoder without needing the
full GX device model yet.

## Build

```sh
./build.sh
```

Outputs `gx_raw_triangle.dol` and `.elf` in this directory.

## Host check

```sh
../../../cpu/build/run_guest gx_raw_triangle.dol 300000
```

Expected capture summary:

```
gx pipe writes=16 captured=64 bytes lost=0 bytes
gx decode status=0 cp=2 ... primitives=1 ... vertices=3
```

The stream sets direct float XYZ position and direct RGBA8 colour, then draws
three vertices with `GX_TRIANGLES`. The normalized packet test uses the same
input shape.
