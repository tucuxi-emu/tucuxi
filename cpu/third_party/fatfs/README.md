# FatFs

[FatFs](https://elm-chan.org/fsw/ff/) R0.16 by ChaN, which reads FAT and exFAT
drives. `LICENSE.txt` is its licence.

From `ff16.zip` (SHA-256
`99f7dc1f7e095356e4a9e3dbe29959090d8b948afe2bbc5441e52fdf4b85449e`). What differs:

- All files have Unix line ends.
- `ffconf.h` has Tucuxi's settings: reading only, exFAT, long names in UTF-8,
  fast seek, sectors up to 4 KB.
- `ffunicode.c` has only the table of code page 437. The others are 1.9 MB and
  not used, as names are in UTF-8.

`ff.c`, `ff.h` and `diskio.h` are otherwise unchanged. `diskio.c` and `ffsystem.c` are left out;
`cpu/src/drive_files.c` has the functions FatFs needs.
