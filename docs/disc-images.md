# Disc images: ISO, WBFS and the boot path

Status: research of 2026-12-18; what Tucuxi has was last checked on 2026-12-30.
The host VM reads ISO and WBFS images, opens their partitions and runs the
disc's loader ([ADR 0022](decisions/0022-disc-images.md)); so far only with
made-up discs. This document records how a Wii disc image is packaged,
contains, what Tucuxi must add, and the procedure for
analysing and booting a WBFS image in the future. The case study is a European
`The Legend of Zelda: Skyward Sword` (Rev 2) WBFS image.

`tools/wbfs.py` implements the container, system-area and partition-metadata
parser. With a user-supplied common key it also decrypts a partition and
writes `boot.bin`, `bi2.bin`, `apploader.img`, `main.dol` and `fst.bin`.
`tools/wad.py` already implements the AES-128-CBC, ticket and key handling it
reuses. Neither tool contains a key or any game data.

## 1. The image on disk

### 1.1 ISO / GCM

A raw Wii disc image is a flat sequence of 512-byte sectors:

| Offset | Size | Contents |
|---|---|---|
| `0x000000` | `0x50000` | System area: disc header, partition table, region, CRC |
| `0x050000` | varies | First partition (usually the update partition) |
| ... | ... | The game partition, channels, ... |

The system area is plaintext. Everything from a partition's `data_offset`
onward is AES-128-CBC ciphertext, with a SHA-1 hash tree interleaved every
`0x8000` bytes. A raw image is therefore *not* a bootable flat file for an
emulator: the partition headers and the encryption have to be interpreted.

### 1.2 WBFS

A `.wbfs` file is a sparse container around the same virtual disc. Its header
is 0x200 bytes:

| Offset | Size | Field |
|---|---|---|
| `0x000` | 4 | Magic `WBFS` |
| `0x004` | 4 | `hd_sec_count`, big endian: file size in `2^hd_sec_sz_s` sectors |
| `0x008` | 1 | `hd_sec_sz_s`, usually 9 (512-byte sectors) |
| `0x009` | 1 | `wbfs_sec_sz_s`, usually 21 (2 MiB blocks) |
| `0x00A` | 2 | Padding |
| `0x00C` | 500 | Disc table; a file image uses `0x01` in slot 0 |
| `0x200` | `0x100` | Copy of the disc header (first 0x100 bytes of the disc) |
| `0x300` | 2 × blocks | wlba table |

The wlba table has one 16-bit big-endian entry per **2 MiB block of the
virtual disc**. Entry `0` means "not stored": reads from that block return
zeros. Any other value is the 2 MiB block of the file that holds it. A virtual
disc read is therefore:

```text
block  = disc_offset / 2 MiB
inner  = disc_offset % 2 MiB
file   = wlba[block] * 2 MiB + inner
```

Dolphin (`DiscIO/WbfsBlob.cpp`) uses `WII_SECTOR_COUNT = 143432 * 2` 32 KiB
sectors, so the virtual disc size is 9,399,959,552 bytes (two 4.7 GB layers)
and the table has `ceil(9,399,959,552 / 2 MiB) = 4,483` entries. This is why
the virtual disc is larger than a single-layer 4.7 GB disc: the address space
reserves both layers. A file's `hd_sec_count * 2^hd_sec_sz_s` must equal the
file size; it is a container invariant, not the virtual disc size.

A WBFS **partition** (as opposed to a file) stores several discs: each disc
gets a `0x100` header copy followed by its own wlba table, and the disc table
points at them. A single-disc `.wbfs` file is the special case at slot 0 with
the table at `0x300`.

Sparse blocks are normal: a scrubbed image leaves unused blocks at zero, and
the container simply omits them. A block that is zero **inside an encrypted
partition** is not normal and is discussed in the case study.

## 2. The disc inside

### 2.1 System area

| Offset | Size | Field |
|---|---|---|
| `0x000` | 6 | Game ID, e.g. `SOUP01` |
| `0x006` | 1 | Disc number |
| `0x007` | 1 | Disc version |
| `0x018` | 4 | Wii magic `0x5D1C9EA3` |
| `0x020` | `0x60` | Title |
| `0x060` | 1 | 0: hashes present (retail) |
| `0x061` | 1 | 0: encryption present (retail) |
| `0x40000` | `0x20` | Partition group table (four groups) |
| `0x4E000` | 4 | Region: 0 Japan, 1 USA, 2 Europe, 4 Korea |
| `0x4E010` | 16 | Age-rating bytes |
| `0x4FFFC` | 4 | CRC-32 of the system area |

The partition table is *not* an array of four entries at `0x40000`. It is four
groups, each a `(count, table_offset >> 2)` pair; each group's sub-table holds
`count` 8-byte entries `(partition_offset >> 2, type)`:

```text
0x40000 + group*8 + 0: u32 count
0x40000 + group*8 + 4: u32 table_offset >> 2
entry:                u32 partition_offset >> 2, u32 type
```

Type 0 is a data (game) partition, 1 an update partition, 2 a channel
installer. A group can be empty. The sub-table is usually immediately after
the group table (`0x40020` for the first group), but the offset is explicit.

### 2.2 Partition header

A partition starts at the offset in the table and is laid out as:

| Offset | Size | Field |
|---|---|---|
| `0x000` | `0x2A4` | Ticket |
| `0x2A4` | 4 | TMD size |
| `0x2A8` | 4 | TMD offset `>> 2` (the offset is normally `0x2C0`) |
| `0x2AC` | 4 | Certificate-chain size |
| `0x2B0` | 4 | Certificate-chain offset `>> 2` (normally `0x4E0`) |
| `0x2B4` | 4 | H3 table offset `>> 2`; the table is always `0x18000` |
| `0x2B8` | 4 | Data offset `>> 2` (the offset is normally `0x20000`) |
| `0x2BC` | 4 | Data size `>> 2` |
| `0x2C0` | varies | TMD (normally here), certificates, H3, data |

The ticket is 0x2A4 bytes. Relevant fields:

| Offset | Size | Field |
|---|---|---|
| `0x1BF` | 16 | Title key, encrypted with the common key |
| `0x1DC` | 8 | Title ID |
| `0x1F1` | 1 | Common-key index (0 for the retail common key) |

The title key is recovered with AES-128-CBC:

```text
title_key = AES-128-CBC-decrypt(common_key, iv, ticket[0x1BF:0x1CF])
common_key = 16-byte console key, index 0
iv         = title_id (8 bytes, big endian) || 8 zero bytes
```

The common key is console-wide, not on the disc. Never ship it: `tools/wad.py`
and `tools/wbfs.py` read it at run time from an OTP dump (`otp.bin`), BootMii's
`keys.bin`, or a raw 16-byte file the user supplies.

The TMD is plaintext in the partition header. Its relevant fields:

| Offset | Size | Field |
|---|---|---|
| `0x140` | 64 | Issuer |
| `0x180` | 1 | TMD version |
| `0x184` | 8 | System version: the IOS the title needs (low 32 bits) |
| `0x18C` | 8 | Title ID |
| `0x194` | 4 | Title type (1 = game) |
| `0x198` | 2 | Group ID |
| `0x1DC` | 2 | Title version |
| `0x1DE` | 2 | Content count |
| `0x1E0` | 2 | Boot index |
| `0x1E4` | 36 × count | Content records: id, index, type, size, SHA-1 |

A disc partition normally has **one** content. Its SHA-1 is not the hash of
the DOL or of the content data: it is the SHA-1 of the **H3 table** (0x18000
bytes). This is why `tools/wbfs.py verify` can check it **without any key**.
The content `size` is the exact decrypted data size; the data area allocates
`ceil(size / 0x7C00)` clusters, so the last cluster may be partially used.
`data_size` is the encrypted size (`clusters * 0x8000`).

### 2.3 Encrypted data

The data area is a sequence of 0x8000 clusters:

| Offset | Size | Field |
|---|---|---|
| `0x000` | `0x400` | Encrypted hash block |
| `0x400` | `0x7C00` | Encrypted user data |

Decryption uses the title key:

- hash block: AES-128-CBC with a zero IV;
- user data: AES-128-CBC with the IV taken from bytes `0x3D0..0x3DF` of the
  **encrypted** hash block.

The decrypted hash block contains the SHA-1 tree:

| Offset | Size | Field |
|---|---|---|
| `0x000` | `0x26C` | 31 H0 hashes: SHA-1 of each 0x400 of user data |
| `0x26C` | `0x014` | Padding |
| `0x280` | `0x0A0` | 8 H1 hashes: one per cluster in this 8-cluster subgroup |
| `0x320` | `0x020` | Padding |
| `0x340` | `0x0A0` | 8 H2 hashes: one per subgroup in this 64-cluster group |
| `0x3E0` | `0x020` | Padding. The data IV is the last 16 bytes of the H2 table (`0x3D0..0x3DF`). |

The global H3 table (unencrypted, at `partition + h3_offset`) has one SHA-1
per 64-cluster group: the SHA-1 of that group's H2 table (bytes
`0x340..0x3DF` of any cluster in the group). The TMD's content SHA-1 is the
SHA-1 of the H3 table. `tools/wbfs.py verify --key` checks H0/H1/H2/H3 for a
sample of clusters, or all with `--all`.

### 2.4 Decrypted data and the boot files

Once the data is decrypted, the partition follows the GameCube layout:

| Offset | Size | Field |
|---|---|---|
| `0x000` | `0x440` | Boot header: game ID, DOL/FST pointers |
| `0x420` | 4 | DOL offset `>> 2` |
| `0x424` | 4 | FST offset `>> 2` |
| `0x428` | 4 | FST size `>> 2` (the size is in 4-byte words) |
| `0x42C` | 4 | Maximum FST size `>> 2` |
| `0x440` | `0x2000` | `bi2.bin` |
| `0x2440` | `0x20` | Apploader header |
| `0x2460` | varies | Apploader code |
| DOL offset | varies | `main.dol` |
| FST offset | varies | File system table |

The apploader header is 0x20 bytes: entry point at `0x10`, body size at
`0x14`, trailer size at `0x18`, and a date string at `0x0`. The apploader is
what the System Menu loads; it reads the DOL and FST with `DVDLowRead` and
jumps to the DOL entry point.

The DOL header is 0x100 bytes:

| Offset | Size | Field |
|---|---|---|
| `0x00` | 7 × 4 | Text section file offsets |
| `0x1C` | 11 × 4 | Data section file offsets |
| `0x48` | 7 × 4 | Text section addresses |
| `0x64` | 11 × 4 | Data section addresses |
| `0x90` | 7 × 4 | Text section sizes |
| `0xAC` | 11 × 4 | Data section sizes |
| `0xD8` | 4 | BSS address |
| `0xDC` | 4 | BSS size |
| `0xE0` | 4 | Entry point |

`cpu/src/dol.c` already parses this header and loads a DOL into guest RAM.

### 2.5 How a Wii boots a disc

1. The System Menu (or a loader) reads the system area and the partition
   table.
2. IOS opens the game partition: it reads the ticket and TMD, decrypts the
   title key with the console's common key, and sets up the AES engine.
3. IOS loads the apploader from the decrypted partition and runs it on the
   PPC.
4. The apploader reads the boot header, loads the DOL sections and the FST,
   clears BSS, sets the boot information and jumps to the DOL entry point.
5. The DOL runs; the SDK's DVD layer reads files through `/dev/di`.

The important consequence for an emulator: `/dev/di` reads are **decrypted**
data. The guest never performs AES itself.

## 3. What Tucuxi has today

- `cpu/include/wii/disc.h`, `cpu/src/disc.c`: ISO and WBFS images, in one file
  or several, the system area, and decrypted partitions. The key is the one of the
  three it is given whose data has the right hash.
- `cpu/include/wii/di.h`, `cpu/src/di.c`, and the `/dev/di` route in
  `cpu/src/ios.c`: `OpenPartition` (an ioctlv), decrypted reads, the system area,
  the drive's errors and its smaller commands. An image that is no Wii disc is
  read as stored.
- `cpu/include/wii/disc_boot.h`, `cpu/src/disc_boot.c`: low memory as the System
  Menu leaves it, and the apploader, run in the interpreter.
- `run_guest <image.iso|image.wbfs>` starts the game on an image. `WII_OTP` names
  the OTP dump with the key.
- `cpu/src/dol.c`, `cpu/include/wii/dol.h`: DOL loading, including text/data
  sections and BSS.
- `cpu/src/boot.c`, `cpu/include/wii/boot.h`: low-memory boot information.
  It writes IOS `0x00090204` (IOS 9) and a fixed game ID
  (`WII_GAME_ID`, default `TEST`); `wii_boot_set_ios()` can override both
  version words from an installed title's TMD.
- `cpu/include/wii/disc_scan.h`, `cpu/src/disc_scan.c`: the images in a folder,
  for a menu.
- `lib/source/machine.c`: `vm_machine_load_disc()` starts a game on the Wii U, with
  the console's own keys (`vm/console_keys.h`). The menu lists the images in
  `sd:/wiiu/vm/discs`. `vm_test`'s report has what reading and decrypting cost
  (`disc ... read_ms= decrypt_ms=`).
- `tools/wad.py`: AES-128-CBC, ticket/TMD parsing, title-key decryption and
  key-file loading. `tools/wbfs.py` reuses those pieces.

## 4. Case study: Skyward Sword (SOUP01, Europe, Rev 2)

`tools/wbfs.py info` on the image reports:

| Field | Value |
|---|---|
| File size | 4,378,853,376 bytes (4,176 MiB) |
| WBFS sector size | 2 MiB (`2^21`) |
| Virtual disc | 4,483 blocks, 9,399,959,552 bytes |
| Mapped blocks | 2,087 of 4,483; last mapped disc block 2,233 |
| Disc ID / title | `SOUP01`, "The Legend of Zelda Skyward Sword" |
| Region | Europe (2) |
| Hashes / encryption | Yes / yes |
| Game partition | offset `0x0F800000` (248 MiB), type 0 |
| Ticket title / key index | `00010000534F5550`, index 0 |
| TMD title / IOS | `00010000534F5550`, IOS 56 (`0x0000000100000038`) |
| Title version | 0 |
| Contents | 1: id 0, type 3, size 4,286,316,544 (`0xFF7C0000`) |
| H3 offset / size | `0x8000` / `0x18000` |
| Data offset / size | `0x20000` / 4,424,597,504 (4.121 GiB), 135,028 clusters |
| H3 SHA-1 | `917199ef6f6cf9d8f79ae296a41942a10b9fac32` |
| TMD content[0] SHA-1 | same, match |

The partition table has only the game partition: the update partition is
absent (removed by the scrub, or never present), which is why the game
partition starts at 248 MiB and the whole 2..248 MiB range is unmapped. That
is harmless for a direct partition boot; it would matter only to the System
Menu's update check.

### 4.1 The large zero region

This image is not a fully populated dump. Measuring the decrypted-data stream
in `0x8000` clusters:

| Range (partition data) | State |
|---|---|
| `0x000000..0x5F8000` (0..5.97 MiB) | Present, mostly non-zero |
| `0x5F8000..0x3850000` (5.97..56.31 MiB) | **All zero**, 50.34 MiB |
| `0x3850000..content size` (56.31 MiB..) | Present, non-zero |

The middle range contains the WBFS hole reported by `info`: 24 unmapped
2 MiB blocks, disc `0x10000000..0x13000000` (48 MiB), plus a little over 2 MiB
of zero data inside neighbouring mapped blocks. The H3 table itself is intact
and matches the TMD, so those zero blocks cannot be the original ciphertext
(AES-encrypting zeros does not produce zeros). The image was scrubbed or
rebuilt, or the dump is incomplete; the H3 entries still describe the original
data.

The zero region is mostly unused space. Hash verification (if enabled) fails
for every cluster in it; an implementation that skips hashes hands the guest
zeros. Only one file overlaps it, as the next section shows.

### 4.2 The decrypted boot files

Decrypting the partition with the user's OTP dump
(`tools/wbfs.py extract --key ~/.tucuxi/keys/otp.bin`) gives:

| File | Offset | Size | Notes |
|---|---|---|---|
| Boot header | `0x0` | `0x440` | DOL pointer `0x3FF00`, FST pointer `0x5BBF00` |
| `bi2.bin` | `0x440` | `0x2000` | |
| Apploader | `0x2440` | 252,580 | Entry `0x812004D0`; init/main/final `0x81200470`/`0x490`/`0x4B0` |
| `main.dol` | `0x3FF00` | 5,750,720 | Entry `0x80004050`; ends at `0x5BBF00` |
| `fst.bin` | `0x5BBF00` | 35,180 | 1,126 entries: 980 files, 145 directories |

The DOL sections are `text0` at `0x80004000` (10,016 bytes), `text1` at
`0x80006C20` (5,068,128), `data0` at `0x80006720` (512), `data1` at
`0x80006920` (768), `data2` at `0x804DC180` (928), `data3` at `0x804DC520`
(32), `data4` at `0x804DC540` (137,728), `data5` at `0x804FDF40` (478,752),
`data6` at `0x80572D60` (15,232) and `data7` at `0x80578300` (38,368). BSS is
at `0x805768E0` (0x103360), ending at `0x80679C40`. The FST ends at
`0x5C486C`, before the zero region at `0x5F8000`: **the whole boot chain is
present**.

The FST lists 980 files totalling 4,229,100,328 bytes. The lowest file offset
is `movie1_en.dat` at `0x368E800` (54.56 MiB), size 21,143,424: it starts
inside the zero region's tail, so its first 1,843,200 bytes (1.76 MiB) read as
zeros. Every other file starts at or after `0x4AB8780` (74.7 MiB), beyond the
zero region. The opening movie is therefore damaged; the rest of the game's
data is present.

The DOL is a retail RVL_SDK build. Its strings name the OS, DVD, GX, WPAD,
KPAD, AX, AI, THP, HBM, KPR, EXI, SI, VI, NAND, SC and DSP libraries, and
include the SDK's "This firmware is an improper version for this SDK" and
"ERROR #002" strings. IOS 56 is not optional.

### 4.3 Host boot experiment

Loading `main.dol` directly on the host VM (`WII_GAME_ID=SOUP`) reaches the
SDK's `OSInit` and stops at the first `sc`, a `dcbf` cache flush at
`0x803A4F3C`, after 2,003,341 instructions. Delivering the `sc` to the guest
(`WII_SC_HALT=0`) does not get further: the guest's exception vector is not installed because the
apploader did not run.

There is an earlier failure in the boot information. `wii_init_boot_info`
leaves arena-low at `0x80004000`, the start of the DOL's text. `OSInit`
computes `arena_high - arena_low` and clears it with `dcbz` from
`0x80004000`, zeroing the DOL's own code at `0x803A2CA0`. A temporary
experiment that set `0x80000030` and `0x8000310C` to the end of the loaded
image's BSS (`0x80679C40`) preserved the code and reached the `sc` above.

The conclusion is the same for both failures: a direct DOL load needs the
apploader's boot-information setup (arena low/high, FST pointer, BI2,
exception vectors), or the real apploader. The fixed values in
`wii_init_boot_info` are for the test fixtures, not for a retail DOL.

### 4.4 How far it gets (2026-12-30)

With `run_guest`, the real apploader and the console's own key, the game starts,
pairs the virtual remote, draws about 170 draws a frame and plays sound. It then
shows its own message that asks for a Wii MotionPlus and a Nunchuk, and waits.
What it needed on the way, all of it general:

- ES ticket views and the running title's TMD (ioctlvs `0x12`, `0x13`, `0x16`,
  `0x1B`, `0x39`, `0x3A`).
- The SYSCONF item `MPLS.MOVIE`, a boolean. Without it the game starts
  `/sys/mpls_movie/player.dol`, a second program on the disc, through
  `ES_LaunchTitle`, which is not emulated.
- Display lists recorded at run time, through the PI FIFO registers.
- Error 7 for the registers of a MotionPlus that is not there.

A second game, for America, reaches its title and the menu for its save files,
with sound and the pointer. It needed a drive that takes its time (ADR 0022).
On a Wii U it saves and plays on into its first game. The pictures are right; it runs
at 50 to 79% of full speed in most scenes. The disc is not what holds it up: 250 reads of
16 MB in all took 1.2 s to read and 0.8 s to decrypt, in a session of 382 s.

### 4.5 What the title needs

- **IOS 56.** The TMD's system version is `0x0000000100000038`; the low word is
  56. The boot information's running/title IOS words must both report IOS 56
  (with a revision the title accepts), not the `0x00090204` default.
- **Region Europe.** The VI must handle a PAL title; the language in SYSCONF
  should be set (the image has English, French, German, Spanish and Italian).
- **Wii MotionPlus.** Skyward Sword requires it. The virtual remote and the
  WPAD extension path must expose MotionPlus registers before the game leaves
  its controller check.
- **GX.** Textures, TEV stages, lighting, EFB copies and XFB output are all
  used. Lighting and several kinds of EFB copy are still missing (see the
  [graphics list](graphics.md)).
- **Audio.** The SDK's AX lists are emulated, and this title's are mixed without an
  unknown command.
- **Save file.** The game expects a NAND save directory for
  `00010000/534F5550`; the host NAND backend can provide it.
- **Performance.** The interpreter is far below 729 MHz; the recompiler is
  the path to a playable title. Booting is still useful before that, but it
  will be slow.

## 5. The process for running a WBFS in the future

### Step 0 — Inspect before writing code

```sh
python3 tools/wbfs.py info   image.wbfs
python3 tools/wbfs.py verify image.wbfs
```

Record: the partitions, the game partition's type-0 entry, the TMD IOS and
title ID, the content size, the H3 hash, and every sparse hole inside the
partition. A hole inside a partition is a red flag.

### Step 1 — Decrypt and inspect the boot files

```sh
python3 tools/wbfs.py extract image.wbfs --key ~/keys/keys.bin --out out/
```

The tool checks the H3 table against the TMD and the first cluster's hashes
before writing anything, so a wrong key fails early. It writes:

- `boot.bin` — the boot header, including the DOL and FST offsets;
- `bi2.bin` — the debug/boot info block;
- `apploader.img` — the real apploader (header + body + trailer);
- `main.dol` — the DOL, ready for disassembly;
- `fst.bin` — the file system table.

The boot header stores the DOL/FST offsets and the **FST size** in 4-byte
words; `extract` shifts all three. Reading the FST size as bytes truncates the
table (the first version of the tool produced 8,795 bytes instead of 35,180
for this image). The tool also prints the DOL section map from the header.

Check that the DOL and FST extents fall inside the populated part of the
partition. A DOL is not an ELF: each section has its own file offset and
address in the 0x100-byte header. Extract a section (`dd` with the offset and
size from the header) and disassemble it with the devkitPro toolchain:

```sh
powerpc-eabi-objdump -D -b binary -m powerpc --adjust-vma=0x80004000 section.bin
```

`--adjust-vma` is the section's address from the DOL header. The entry point
is at DOL `0xE0`; the apploader entry is at `apploader.img` `0x10`. Look for
the SDK version, the `OSReport` strings and the first IOS calls; they tell you
which services the boot path needs.

### Step 2 — Add a blob layer

Add a host-side `wii_blob` (or extend `wii_di`) with a single operation:

```c
bool blob_read(wii_blob *blob, uint64_t offset, void *buffer, size_t length);
uint64_t blob_size(const wii_blob *blob);
```

Implement two backends:

1. **raw ISO/GCM**: the current `wii_di` behaviour, with the size check.
2. **WBFS file**: parse the header and wlba table, enforce
   `hd_sec_count * 2^hd_sec_sz_s == file_size`, return zeros for unmapped
   blocks, and translate each read as `wlba[offset / 2 MiB] * 2 MiB +
   offset % 2 MiB`.

Tests use synthetic WBFS images built in the test (as
`tools/tests/test_wbfs.py` does), never a retail image. Cover: a mapped block,
an unmapped block, a read crossing a block boundary, a truncated file, a bad
magic, and a header/file-size mismatch.

### Step 3 — Add the disc/partition layer

On top of the blob:

- parse the system area (disc header, four partition groups, region);
- expose partitions as `(offset, type)`;
- read a partition header: ticket, TMD, cert chain, H3, data offset/size;
- decrypt the title key with the user's common key;
- decrypt a cluster: hash block with IV 0, data with the hash block's
  `0x3D0..0x3DF` as IV;
- implement the H0/H1/H2/H3 chain, at least for verification and debugging.

Keep this layer independent of `/dev/di`: the same code should serve an ISO,
a WBFS file and, later, a disc image on SD/USB. Tests use a fake common key
and a synthetic partition with a known hash tree.

### Step 4 — Wire `/dev/di`

`cpu/src/di.c` currently reads the image as stored. The retail ABI needs:

| Command | Behaviour |
|---|---|
| `OpenPartition` (0x8B) | Read the partition header, decrypt the title key, remember the partition; return success or a security error |
| `Read` (0x71) | Read **decrypted** data at the partition-relative position |
| `Seek` (0xAB) | Set the partition-relative position |
| `ClosePartition` (0x8C) | Forget the partition |
| `UnencryptedRead` (0x8D) | Keep the raw system-area read (0..0x50000) |
| `ReadDiskID` (0x70) | Read the disc header's first 0x20 bytes |
| `GetLength` (0x83) | Report the transfer length the SDK expects |

`GetLength`, `Seek` and the read bounds must use the **virtual disc size**,
not the container file size. The read path must clamp to the content size
from the TMD, and a read from an unmapped or zero cluster must be an explicit
decision (zeros with a warning is the current Dolphin-like behaviour when
hashes are off).

The first `sc` a retail title executes is usually a cache flush (`dcbf`, as in
this title at `0x803A4F3C`), not an IOS request. The VM delivers it to the guest's
exception vector when there is a handler at `0xC00`, and ends the run when there
is none, which is what happens while the vector setup is missing.

Add guest tests for: open/close, a read from the system area, a read from the
game partition that returns known plaintext, a seek, and a read past the end.
The synthetic WBFS/ISO fixture can reuse the Python builder's layout.

### Step 5 — Boot

Two options, in order of fidelity:

1. **Run the real apploader.** Load the apploader into guest RAM, set up the
   boot information, and run it. The apploader performs the DOL/FST reads and
   the entry jump exactly as on hardware. This needs working `/dev/di` reads
   first.
2. **A native loader.** Read the boot header, load the DOL and FST directly,
   clear BSS, write the boot information, and jump to the DOL entry. This is
   simpler and useful for bringing up the graphics/audio paths before the DI
   path is complete, but it bypasses the apploader's own checks.

Either way:

- take the game ID, title ID, IOS number and region from the disc, not from
  environment variables (`WII_GAME_ID` is a test hook);
- set `0x80003140` and `0x80003188` to the TMD's IOS with
  `wii_boot_set_ios()`;
- set arena-low (`0x80000030` and `0x8000310C`) to the end of the loaded
  image and BSS, not the fixture value `0x80004000`; `OSInit` clears the arena
  and will otherwise zero the DOL's own text (observed at `0x803A2CA0`);
- install the low-memory exception vectors and write the real DOL/FST
  pointers into the boot information; a direct DOL load that only sets the
  fixed `wii_init_boot_info` values ends at the first `sc`, because there is no
  handler at `0xC00` (with `WII_SC_HALT=0` it runs on into the empty vector);
- keep `WII_GAME_ID`/`WII_DISC_IMAGE` as explicit test overrides.

### Step 6 — ES, NAND and identity

The apploader and the game use `/dev/es` and `/dev/fs`. Add:

- `ES_GetTitleId` from the disc's title ID;
- the disc's ticket/TMD to the ES view (the game may call `ES_GetTMDView` or
  read its own ticket);
- a NAND save directory `/title/00010000/534F5550` (the low title ID) and the
  SYSCONF language matching the region;
- the right error codes for unsupported ioctls.

### Step 7 — First boot and debugging

Run with the disc image attached, `WII_GAME_ID=SOUP`, the IOS set to 56 and a
NAND directory. Add a DI read trace (offset, length, partition) and a
decrypted-block dump on the first failure. If the guest hangs, use
`WII_BREAK` at the exception handler, `WII_TRACE` and `WII_WATCH_GPR` as
described in `AGENTS.md`. Compare the read sequence with Dolphin's
`DIDevice`/`VolumeWii` logs for the same disc.

### Step 8 — After boot

Only then do the title-specific blockers matter: MotionPlus in WPAD, TEV and
textures in GX, EFB copies, audio, PAL VI timing, and the recompiler for
speed. The case study lists what this game needs.

## 6. Adding a new image: checklist

1. `tools/wbfs.py info` — game ID, region, partition(s), TMD IOS/title ID,
   content size, H3 hash, sparse holes.
2. `tools/wbfs.py verify` — H3 vs TMD; with the key, sample hashes.
3. `tools/wbfs.py extract --key ... --out ...` — check the DOL/FST offsets
   against the populated range; disassemble the DOL.
4. If the image is scrubbed or has holes inside the partition, re-dump it
   before treating a boot failure as an emulator bug.
5. Note the title's IOS, region, controller requirements and the first
   unsupported IOS ioctl in the trace.

## 7. Tests, keys and legal rules

- **No keys in the repository.** `tools/wbfs.py` reads `otp.bin`, `keys.bin`
  or a raw 16-byte file at run time; the test suite uses a made-up key.
- **No game data in the repository or CI.** The WBFS test builds a synthetic
  image with a fake common key, fake title key, fake TMD and a small fake
  DOL; it is the only image the tests use.
- **Hashes are checked before extraction.** A wrong key or a damaged image
  fails at the first cluster, not in the middle of a boot.
- **A sparse hole inside a partition is a verification failure.** The tool
  reports it and `verify` exits non-zero. Outside a partition, a hole is
  normal scrubbing.

## 8. Commands and offsets

```sh
# Container and metadata, no key needed
python3 tools/wbfs.py info image.wbfs

# Structure + H3 table; with a key, sample or all cluster hashes
python3 tools/wbfs.py verify image.wbfs [--key ~/keys/keys.bin] [--all]

# Decrypt and extract the boot files
python3 tools/wbfs.py extract image.wbfs --key ~/keys/keys.bin --out out/

# Copy a virtual-disc range (no key)
python3 tools/wbfs.py dump image.wbfs --offset 0x0 --length 0x1000 --out head.bin
```

Key offsets used by the tool:

| What | Where |
|---|---|
| WBFS header | file `0x000` |
| WBFS disc header copy / wlba | file `0x200` / `0x300` |
| Partition group table | disc `0x40000` |
| Region | disc `0x4E000` |
| Ticket / TMD size / TMD offset | partition `0x000` / `0x2A4` / `0x2A8 << 2` |
| H3 offset / data offset / data size | partition `0x2B4` / `0x2B8` / `0x2BC`, each `<< 2` |
| Title key / title ID / common-key index | ticket `0x1BF` / `0x1DC` / `0x1F1` |
| TMD IOS / title ID / contents | TMD `0x184` / `0x18C` / `0x1E4` |
| Cluster hash / data | cluster `0x000` / `0x400` |
| Data IV | encrypted hash block `0x3D0..0x3DF` |
| Boot DOL / FST / FST size | decrypted data `0x420` / `0x424` / `0x428`, each `<< 2` |
| Apploader entry / body / trailer | decrypted data `0x2440 + 0x10` / `+0x14` / `+0x18` |

## References

- WiiBrew: [Wii disc](https://wiibrew.org/wiki/Wii_disc), [WBFS](https://wiibrew.org/wiki/WBFS),
  [Ticket](https://wiibrew.org/wiki/Ticket), [Title metadata](https://wiibrew.org/wiki/Title_metadata),
  [Apploader](https://wiibrew.org/wiki/Apploader).
- Dolphin: `Source/Core/DiscIO/WbfsBlob.cpp`, `VolumeWii.cpp`,
  `Source/Core/Core/IOS/ES/Formats.cpp` (ticket/TMD), `Source/Core/Core/IOS/DI/DI.cpp`.
- YAGCD chapters 13 and 18 (GameCube/Wii disc and apploader layout).
- The project's `docs/phase3.md` (`/dev/di`) and `docs/roadmap.md` (M5).
