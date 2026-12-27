# Wii Programs

Small Wii programs that test one part of Tucuxi each. `build.sh` in each folder
builds its `.dol` with the pinned build container; each README says what to
expect on the host VM and on a Wii U.

| Program | Tests |
|---|---|
| [`console_demo`](console_demo/README.md) | Video setup and libogc's text console |
| [`gx_cpu_bench`](gx_cpu_bench/README.md) | CPU speed and correctness, with a checksum |
| [`gx_cull`](gx_cull/README.md) | Which faces GX culls |
| [`gx_light`](gx_light/README.md) | Register colours, lights and the second colour channel |
| [`gx_copies`](gx_copies/README.md) | EFB copies at half size, in greyscale, of one channel and of the depth |
| [`gx_pixel`](gx_pixel/README.md) | Logic operations, fog, depth from a texture, fixed alpha, a framebuffer without alpha |
| [`gx_mipmap`](gx_mipmap/README.md) | Mipmaps, LOD range and bias, anisotropic filtering |
| [`gx_scissor`](gx_scissor/README.md) | The scissor box and its offset, line and point sizes |
| [`gx_efb_copy`](gx_efb_copy/README.md) | EFB copies to a texture and to the XFB |
| [`gx_libogc_spin`](gx_libogc_spin/README.md) | An animated picture without textures |
| [`gx_libogc_textured`](gx_libogc_textured/README.md) | Indexed vertices, textures, a palette and TEV |
| [`gx_libogc_textured_spin`](gx_libogc_textured_spin/README.md) | The same, animated |
| [`gx_libogc_triangle`](gx_libogc_triangle/README.md) | One triangle through libogc |
| [`gx_raw_triangle`](gx_raw_triangle/README.md) | GX capture without `GX_Init` |
| [`rel_probe`](rel_probe/README.md) | Linking and calling a REL module |
| [`wiimote`](wiimote/README.md) | devkitPro's Wii Remote example, unmodified |
| [`wpad_test`](wpad_test/README.md) | Buttons, pointer and tilt, on screen |

Fixtures that report through guest memory instead of the screen are in
`cpu/tests/guest/`.
