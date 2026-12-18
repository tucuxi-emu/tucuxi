#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Inspect a Wii disc image stored in a WBFS container, and extract its boot files.

A `.wbfs` file is not a flat ISO. Its header describes a sparse map of 2 MiB
blocks; a virtual Wii disc offset is translated through the map before the
file is read. The disc itself is a normal Wii disc: a system area with the
partition table, then AES-encrypted partitions that hold the apploader, the
DOL and the FST.

`info` needs no key and prints the container, the disc header and every
partition's ticket/TMD metadata. `verify` checks the WBFS map, the sparse
holes and (with `--key`) the hash tree. `extract` decrypts a partition and
writes boot.bin, bi2.bin, apploader.img, main.dol and fst.bin so the boot code
can be disassembled.

The common key is never part of this tool or the repository. It is read at
run time from a file the user dumped from their own console: a Wii U OTP dump
(otp.bin, 1024 bytes), BootMii's keys.bin, or a raw 16-byte key. The same
`--key` file works for `tools/wad.py`.

Formats: WiiBrew "Wii disc", "WBFS", "Ticket", "Title metadata"; Dolphin
`DiscIO/WbfsBlob.cpp` and `DiscIO/VolumeWii.cpp`.

Usage:
    wbfs.py info    <file.wbfs>
    wbfs.py verify  <file.wbfs> [--key <otp.bin|keys.bin|key16.bin>] [--all]
    wbfs.py extract <file.wbfs> --key <file> --out <dir>
    wbfs.py dump    <file.wbfs> --offset <hex> --length <bytes> --out <file>
"""

import argparse
import hashlib
import os
import struct
import sys

import wad as wadtool

WII_SECTOR_SIZE = 0x8000
# Dolphin's WbfsBlob uses two layers' worth of Wii sectors as the addressable
# disc size, even for a single-layer image.
WII_SECTOR_COUNT = 143432 * 2
WII_DISC_SIZE = WII_SECTOR_COUNT * WII_SECTOR_SIZE
PARTITION_TABLE_OFFSET = 0x40000
PARTITION_HEADER_SIZE = 0x2C0
H3_TABLE_SIZE = 0x18000
CLUSTER_SIZE = 0x8000
BLOCK_HEADER_SIZE = 0x400
BLOCK_DATA_SIZE = 0x7C00
BLOCKS_PER_GROUP = 0x40
BLOCKS_PER_SUBGROUP = 8

TIK_TITLE_KEY = wadtool.TIK_TITLE_KEY
TIK_TITLE_ID = wadtool.TIK_TITLE_ID
TIK_COMMON_KEY_INDEX = 0x1F1
TMD_IOS = wadtool.TMD_IOS
TMD_TITLE_ID = wadtool.TMD_TITLE_ID
TMD_TITLE_TYPE = wadtool.TMD_TITLE_TYPE
TMD_GROUP = wadtool.TMD_GROUP
TMD_VERSION = wadtool.TMD_VERSION
TMD_COUNT = wadtool.TMD_COUNT
TMD_BOOT = wadtool.TMD_BOOT
TMD_CONTENTS = wadtool.TMD_CONTENTS
TMD_CONTENT_SIZE = wadtool.TMD_CONTENT_SIZE

DOL_HEADER = 0x100
DOL_TEXT_SECTIONS = 7
DOL_DATA_SECTIONS = 11


class WbfsError(Exception):
    pass


def be16(blob, offset):
    return struct.unpack_from(">H", blob, offset)[0]


def be32(blob, offset):
    return struct.unpack_from(">I", blob, offset)[0]


def be64(blob, offset):
    return struct.unpack_from(">Q", blob, offset)[0]


class Blob:
    """A virtual Wii disc backed by a WBFS file.

    The header maps each 2 MiB block of the virtual disc to a 2 MiB block of
    the file. A zero entry means the block is not stored: reads from it return
    zeros, which is how a scrubbed image represents unused space.
    """

    def __init__(self, path):
        self.path = path
        self.file = open(path, "rb")
        self.size = os.path.getsize(path)
        header = self.file.read(0x400)
        if len(header) < 0x400 or header[:4] != b"WBFS":
            raise WbfsError("not a WBFS file (bad magic)")
        self.hd_sector_count = be32(header, 4)
        self.hd_sector_shift = header[8]
        self.wbfs_sector_shift = header[9]
        self.hd_sector_size = 1 << self.hd_sector_shift
        self.wbfs_sector_size = 1 << self.wbfs_sector_shift
        self.disc_table = header[0x0C:0x0C + 500]
        self.disc_header = header[0x200:0x300]
        self.blocks = (WII_DISC_SIZE + self.wbfs_sector_size - 1) // self.wbfs_sector_size
        if self.hd_sector_count * self.hd_sector_size != self.size:
            raise WbfsError("header size does not match the file size "
                            f"({self.hd_sector_count * self.hd_sector_size} != {self.size})")
        self.file.seek(0x300)
        raw = self.file.read(2 * self.blocks)
        if len(raw) < 2 * self.blocks:
            raise WbfsError("WBFS map is truncated")
        self.wlba = list(struct.unpack(f">{self.blocks}H", raw))

    def close(self):
        self.file.close()

    def block_mapped(self, block):
        return 0 <= block < self.blocks and self.wlba[block] != 0

    def read(self, offset, length):
        if offset < 0 or length < 0 or offset + length > WII_DISC_SIZE:
            raise WbfsError(f"read 0x{offset:x}+0x{length:x} is outside the virtual disc")
        out = bytearray()
        position = offset
        remaining = length
        while remaining:
            block = position // self.wbfs_sector_size
            within = position % self.wbfs_sector_size
            take = min(remaining, self.wbfs_sector_size - within)
            if not self.block_mapped(block):
                out += bytes(take)
            else:
                self.file.seek(self.wlba[block] * self.wbfs_sector_size + within)
                data = self.file.read(take)
                if len(data) != take:
                    raise WbfsError("short read from the WBFS file")
                out += data
            position += take
            remaining -= take
        return bytes(out)

    def mapped_blocks(self):
        return [i for i, value in enumerate(self.wlba) if value]

    def missing_runs(self, first, last):
        """Runs of unmapped blocks in [first, last]."""
        runs = []
        start = None
        for block in range(first, last + 1):
            if not self.block_mapped(block) and start is None:
                start = block
            elif self.block_mapped(block) and start is not None:
                runs.append((start, block - 1))
                start = None
        if start is not None:
            runs.append((start, last))
        return runs


class Tmd:
    def __init__(self, data):
        if len(data) < TMD_CONTENTS:
            raise WbfsError("TMD is truncated")
        self.data = data
        self.ios = be64(data, TMD_IOS)
        self.title_id = be64(data, TMD_TITLE_ID)
        self.title_type = be32(data, TMD_TITLE_TYPE)
        self.group = be16(data, TMD_GROUP)
        self.version = be16(data, TMD_VERSION)
        self.count = be16(data, TMD_COUNT)
        self.boot_index = be16(data, TMD_BOOT)
        end = TMD_CONTENTS + self.count * TMD_CONTENT_SIZE
        if len(data) < end:
            raise WbfsError("TMD content list is truncated")
        self.contents = []
        for i in range(self.count):
            entry = data[TMD_CONTENTS + i * TMD_CONTENT_SIZE:
                         TMD_CONTENTS + (i + 1) * TMD_CONTENT_SIZE]
            content_id, index, kind, size = struct.unpack(">IHHQ", entry[:16])
            self.contents.append(dict(id=content_id, index=index, type=kind,
                                      size=size, sha1=entry[16:36]))

    @property
    def game_id(self):
        raw = self.title_id.to_bytes(8, "big")[4:]
        if all(0x20 <= byte < 0x7F for byte in raw):
            return raw.decode("ascii")
        return f"{self.title_id:016x}"


class Partition:
    def __init__(self, disc, offset, kind):
        self.disc = disc
        self.offset = offset
        self.kind = kind
        self.header = disc.read(offset, PARTITION_HEADER_SIZE)
        self.ticket = self.header[:0x2A4]
        self.tmd_size = be32(self.header, 0x2A4)
        self.tmd_offset = be32(self.header, 0x2A8) << 2
        self.cert_size = be32(self.header, 0x2AC)
        self.cert_offset = be32(self.header, 0x2B0) << 2
        self.h3_offset = be32(self.header, 0x2B4) << 2
        self.data_offset = be32(self.header, 0x2B8) << 2
        self.data_size = be32(self.header, 0x2BC) << 2
        self.tmd = Tmd(disc.read(offset + self.tmd_offset, self.tmd_size))
        self.h3 = disc.read(offset + self.h3_offset, H3_TABLE_SIZE)
        self.title_id = be64(self.ticket, TIK_TITLE_ID)
        self.common_key_index = self.ticket[TIK_COMMON_KEY_INDEX]
        self.clusters = self.data_size // CLUSTER_SIZE
        self.decrypted_capacity = self.clusters * BLOCK_DATA_SIZE
        self._cache_index = None
        self._cache_data = None

    @property
    def end(self):
        return self.offset + self.data_offset + self.data_size

    def title_key(self, common_key, pure=False):
        if self.title_id != self.tmd.title_id:
            raise WbfsError("ticket and TMD name different titles")
        if self.common_key_index >= 1:
            raise WbfsError(f"common key index {self.common_key_index} is not supported")
        iv = self.title_id.to_bytes(8, "big") + bytes(8)
        encrypted = self.ticket[TIK_TITLE_KEY:TIK_TITLE_KEY + 16]
        return wadtool.aes_cbc(common_key, iv, encrypted, pure=pure)

    def _decrypt_cluster(self, index, key, pure):
        if index >= self.clusters:
            raise WbfsError(f"cluster {index} is past the partition data")
        raw = self.disc.read(self.offset + self.data_offset + index * CLUSTER_SIZE,
                             CLUSTER_SIZE)
        hashes = wadtool.aes_cbc(key, bytes(16), raw[:BLOCK_HEADER_SIZE], pure=pure)
        data = wadtool.aes_cbc(key, raw[0x3D0:0x3E0], raw[BLOCK_HEADER_SIZE:], pure=pure)
        return raw, hashes, data

    def read(self, offset, length, key, pure=False):
        """Read decrypted partition data (the concatenated 0x7C00 data blocks)."""
        if offset < 0 or length < 0 or offset + length > self.decrypted_capacity:
            raise WbfsError(f"read 0x{offset:x}+0x{length:x} is outside the partition data")
        out = bytearray()
        position = offset
        remaining = length
        while remaining:
            index = position // BLOCK_DATA_SIZE
            within = position % BLOCK_DATA_SIZE
            take = min(remaining, BLOCK_DATA_SIZE - within)
            if index != self._cache_index:
                _, _, self._cache_data = self._decrypt_cluster(index, key, pure)
                self._cache_index = index
            out += self._cache_data[within:within + take]
            position += take
            remaining -= take
        return bytes(out)

    def check_hashes(self, index, key, pure=False):
        """Check one cluster's H0/H1/H2 and H3 links; return (ok, detail)."""
        raw, hashes, data = self._decrypt_cluster(index, key, pure)
        for i in range(31):
            if hashlib.sha1(data[i * 0x400:(i + 1) * 0x400]).digest() != hashes[i * 20:(i + 1) * 20]:
                return False, f"H0[{i}]"
        h1 = hashlib.sha1(hashes[0:0x26C]).digest()
        if h1 != hashes[0x280 + (index % BLOCKS_PER_SUBGROUP) * 20:
                         0x280 + (index % BLOCKS_PER_SUBGROUP + 1) * 20]:
            return False, "H1"
        h2 = hashlib.sha1(hashes[0x280:0x320]).digest()
        subgroup = (index // BLOCKS_PER_SUBGROUP) % BLOCKS_PER_SUBGROUP
        if h2 != hashes[0x340 + subgroup * 20:0x340 + (subgroup + 1) * 20]:
            return False, "H2"
        group = index // BLOCKS_PER_GROUP
        if 0 <= group < len(self.h3) // 20:
            if hashlib.sha1(hashes[0x340:0x3E0]).digest() != self.h3[group * 20:(group + 1) * 20]:
                return False, "H3"
        return True, "ok"


class Disc:
    def __init__(self, blob):
        self.blob = blob
        self.header = blob.disc_header
        self.game_id = self.header[0:6].decode("ascii", "replace")
        self.title = self.header[0x20:0x80].split(b"\0")[0].decode("ascii", "replace")
        self.region = be32(blob.read(0x4E000, 4), 0)
        self.has_hashes = self.header[0x60] == 0
        self.has_encryption = self.header[0x61] == 0
        self.partitions = []
        for group in range(4):
            base = PARTITION_TABLE_OFFSET + group * 8
            count = be32(blob.read(base, 4), 0)
            table = be32(blob.read(base + 4, 4), 0) << 2
            for i in range(count):
                entry = blob.read(table + i * 8, 8)
                self.partitions.append(Partition(blob, be32(entry, 0) << 2,
                                                 be32(entry, 4)))

    @property
    def game_partition(self):
        return next((p for p in self.partitions if p.kind == 0), None)


REGIONS = {0: "Japan", 1: "USA", 2: "Europe", 4: "Korea"}


def region_name(code):
    return REGIONS.get(code, f"unknown ({code})")


def load_key(path, pure=False):
    try:
        return wadtool.read_common_key(path)
    except wadtool.WadError as error:
        raise WbfsError(str(error)) from error


def describe(blob, disc):
    print(f"file              {blob.path}")
    print(f"file size         {blob.size:,} bytes ({blob.size / 2**20:.2f} MiB)")
    print(f"WBFS sectors      {blob.wbfs_sector_size:,} bytes "
          f"({blob.wbfs_sector_size // 2**20} MiB)")
    print(f"virtual disc      {blob.blocks:,} blocks, {WII_DISC_SIZE:,} bytes")
    mapped = blob.mapped_blocks()
    print(f"mapped blocks     {len(mapped):,} / {blob.blocks:,} "
          f"(last mapped disc block {max(mapped) if mapped else 0}, "
          f"last file block {max(blob.wlba) if mapped else 0})")
    print(f"disc header       {disc.game_id}  {disc.title!r}")
    print(f"region            {region_name(disc.region)}")
    print(f"hashes/encryption {'yes' if disc.has_hashes else 'no'} / "
          f"{'yes' if disc.has_encryption else 'no'}")

    if not disc.partitions:
        print("partitions        none")
        return
    for number, part in enumerate(disc.partitions):
        label = {0: "game", 1: "update", 2: "channel"}.get(part.kind, "unknown")
        print(f"\npartition {number}       offset 0x{part.offset:010x} "
              f"({part.offset / 2**20:.1f} MiB), type {part.kind} ({label})")
        print(f"  ticket          title {part.title_id:016x}, "
              f"common key index {part.common_key_index}")
        print(f"  TMD             title {part.tmd.title_id:016x} ({part.tmd.game_id}), "
              f"IOS {part.tmd.ios & 0xFFFFFFFF} (0x{part.tmd.ios:016x}), "
              f"version {part.tmd.version}")
        print(f"  contents        {part.tmd.count}")
        for content in part.tmd.contents:
            print(f"    content {content['index']}: id {content['id']:08x}, "
                  f"type {content['type']:04x}, size {content['size']:,} "
                  f"(0x{content['size']:x})")
        print(f"  H3 table        offset 0x{part.h3_offset:x}, size 0x{H3_TABLE_SIZE:x}")
        print(f"  data            offset 0x{part.data_offset:x}, size {part.data_size:,} "
              f"({part.data_size / 2**30:.3f} GiB), {part.clusters} clusters")
        h3_hash = hashlib.sha1(part.h3).hexdigest()
        tmd_hash = part.tmd.contents[0]["sha1"].hex() if part.tmd.contents else None
        print(f"  H3 SHA-1        {h3_hash}")
        if tmd_hash:
            print(f"  TMD content[0]  {tmd_hash}  "
                  f"({'match' if h3_hash == tmd_hash else 'MISMATCH'})")
        missing = blob.missing_runs(part.offset // blob.wbfs_sector_size,
                                    (part.end - 1) // blob.wbfs_sector_size)
        if missing:
            total = sum((last - first + 1) for first, last in missing)
            print(f"  sparse holes    {total} blocks ({total * blob.wbfs_sector_size / 2**20:.0f} MiB) "
                  f"inside the partition:")
            for first, last in missing:
                print(f"    0x{first * blob.wbfs_sector_size:010x}.."
                      f"0x{(last + 1) * blob.wbfs_sector_size:010x}")
        else:
            print("  sparse holes    none inside the partition")


def command_info(args):
    blob = Blob(args.image)
    try:
        disc = Disc(blob)
        describe(blob, disc)
    finally:
        blob.close()


def command_verify(args):
    blob = Blob(args.image)
    failed = False
    try:
        disc = Disc(blob)
        describe(blob, disc)
        key = load_key(args.key) if args.key else None
        print()
        for number, part in enumerate(disc.partitions):
            missing = blob.missing_runs(part.offset // blob.wbfs_sector_size,
                                        (part.end - 1) // blob.wbfs_sector_size)
            if missing:
                failed = True
                print(f"partition {number}: {len(missing)} sparse hole(s) inside the "
                      "partition; reads there return zeros")
            if part.tmd.contents:
                expected = part.tmd.contents[0]["sha1"]
                actual = hashlib.sha1(part.h3).digest()
                if expected != actual:
                    failed = True
                    print(f"partition {number}: H3 table SHA-1 mismatch")
                else:
                    print(f"partition {number}: H3 table SHA-1 matches the TMD")
            if part.tmd.contents and part.decrypted_capacity < part.tmd.contents[0]["size"]:
                failed = True
                print(f"partition {number}: data area is smaller than the TMD content")
            if not key:
                print(f"partition {number}: no key, cluster hashes not checked")
                continue
            try:
                title_key = part.title_key(key, pure=args.pure)
            except WbfsError as error:
                failed = True
                print(f"partition {number}: {error}")
                continue
            if args.all:
                indexes = range(part.clusters)
            else:
                sample = min(args.sample, part.clusters)
                indexes = range(sample)
            checked = 0
            for index in indexes:
                ok, detail = part.check_hashes(index, title_key, pure=args.pure)
                checked += 1
                if not ok:
                    failed = True
                    print(f"partition {number}: cluster {index} failed at {detail}")
                    break
            else:
                print(f"partition {number}: {checked} cluster(s) verified")
    finally:
        blob.close()
    return 1 if failed else 0


def dol_size(dol):
    if len(dol) < DOL_HEADER:
        raise WbfsError("DOL is truncated")
    end = 0
    for i in range(DOL_TEXT_SECTIONS):
        offset = be32(dol, 0x00 + i * 4)
        size = be32(dol, 0x90 + i * 4)
        end = max(end, offset + size)
    for i in range(DOL_DATA_SECTIONS):
        offset = be32(dol, 0x1C + i * 4)
        size = be32(dol, 0xAC + i * 4)
        end = max(end, offset + size)
    return (end + 0x1F) & ~0x1F


def dol_entry(dol):
    return be32(dol, 0xE0)


def dol_sections(dol):
    """(name, file offset, address, size) for every non-empty DOL section."""
    sections = []
    for i in range(DOL_TEXT_SECTIONS):
        sections.append((f"text{i}", be32(dol, 0x00 + i * 4),
                         be32(dol, 0x48 + i * 4), be32(dol, 0x90 + i * 4)))
    for i in range(DOL_DATA_SECTIONS):
        sections.append((f"data{i}", be32(dol, 0x1C + i * 4),
                         be32(dol, 0x64 + i * 4), be32(dol, 0xAC + i * 4)))
    return [section for section in sections if section[3]]


def write(path, data):
    with open(path, "wb") as file:
        file.write(data)


def command_extract(args):
    blob = Blob(args.image)
    try:
        disc = Disc(blob)
        part = disc.game_partition or (disc.partitions[0] if disc.partitions else None)
        if part is None:
            raise WbfsError("the image has no partition")
        key = load_key(args.key)
        if not part.tmd.contents:
            raise WbfsError("the partition has no TMD content")
        size = part.tmd.contents[0]["size"]
        if size > part.decrypted_capacity:
            raise WbfsError("the TMD content is larger than the partition data")
        expected = part.tmd.contents[0]["sha1"]
        if hashlib.sha1(part.h3).digest() != expected:
            raise WbfsError("H3 table SHA-1 does not match the TMD (wrong image or key?)")
        title_key = part.title_key(key, pure=args.pure)
        ok, detail = part.check_hashes(0, title_key, pure=args.pure)
        if not ok:
            raise WbfsError(f"cluster 0 does not match its hashes at {detail} "
                            "(wrong common key, or a damaged image)")
        os.makedirs(args.out, exist_ok=True)

        boot = part.read(0, 0x440, title_key, pure=args.pure)
        bi2 = part.read(0x440, 0x2000, title_key, pure=args.pure)
        dol_offset = be32(boot, 0x420) << 2
        fst_offset = be32(boot, 0x424) << 2
        # The boot header stores both offsets and the FST size in 4-byte words.
        fst_size = be32(boot, 0x428) << 2
        if dol_offset >= size:
            raise WbfsError(f"DOL offset 0x{dol_offset:x} is outside the content")
        dol_header = part.read(dol_offset, 0x100, title_key, pure=args.pure)
        size_of_dol = dol_size(dol_header)
        if size_of_dol == 0:
            raise WbfsError("the DOL header has no sections")
        dol = part.read(dol_offset, min(size_of_dol, size - dol_offset),
                        title_key, pure=args.pure)
        app_header = part.read(0x2440, 0x20, title_key, pure=args.pure)
        app_size = be32(app_header, 0x14) + be32(app_header, 0x18)
        apploader = part.read(0x2440, 0x20 + app_size, title_key, pure=args.pure)
        fst = part.read(fst_offset, fst_size, title_key, pure=args.pure) if fst_size else b""

        write(os.path.join(args.out, "boot.bin"), boot)
        write(os.path.join(args.out, "bi2.bin"), bi2)
        write(os.path.join(args.out, "apploader.img"), apploader)
        write(os.path.join(args.out, "main.dol"), dol)
        if fst:
            write(os.path.join(args.out, "fst.bin"), fst)
        if args.dump_partition:
            path = os.path.join(args.out, "partition.bin")
            with open(path, "wb") as file:
                position = 0
                while position < size:
                    chunk = part.read(position, min(1 << 20, size - position),
                                      title_key, pure=args.pure)
                    file.write(chunk)
                    position += len(chunk)

        print(f"game              {disc.game_id}  {disc.title!r}")
        print(f" title id          {part.tmd.title_id:016x}")
        print(f" IOS               {part.tmd.ios & 0xFFFFFFFF}")
        print(f" content size      {size:,} bytes")
        print(f" DOL offset        {dol_offset:#x}, entry 0x{dol_entry(dol):08x}, "
              f"size {len(dol):,}")
        for name, offset, address, section_size in dol_sections(dol):
            print(f"   {name:5s} file {offset:#07x} address 0x{address:08x} "
                  f"size {section_size:,}")
        print(f" FST offset        {fst_offset:#x}, size {fst_size:,}")
        print(f" apploader         entry 0x{be32(app_header, 0x10):08x}, "
              f"size {app_size:,}")
        print(f"written            {args.out}")
    finally:
        blob.close()


def command_dump(args):
    blob = Blob(args.image)
    try:
        data = blob.read(args.offset, args.length)
        write(args.out, data)
        print(f"wrote {len(data):,} bytes from 0x{args.offset:x} to {args.out}")
    finally:
        blob.close()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)

    info = sub.add_parser("info", help="print container, disc and partition metadata")
    info.add_argument("image")
    info.set_defaults(func=command_info)

    verify = sub.add_parser("verify", help="check the map, the H3 table and cluster hashes")
    verify.add_argument("image")
    verify.add_argument("--key", help="common key file (otp.bin, keys.bin or 16 bytes)")
    verify.add_argument("--all", action="store_true", help="check every cluster, not a sample")
    verify.add_argument("--sample", type=int, default=64, help="clusters to check (default 64)")
    verify.add_argument("--pure", action="store_true", help="force the pure-Python AES")
    verify.set_defaults(func=command_verify)

    extract = sub.add_parser("extract", help="decrypt the game partition's boot files")
    extract.add_argument("image")
    extract.add_argument("--key", required=True, help="common key file")
    extract.add_argument("--out", required=True, help="output directory")
    extract.add_argument("--pure", action="store_true", help="force the pure-Python AES")
    extract.add_argument("--dump-partition", action="store_true",
                         help="also write the whole decrypted partition (large)")
    extract.set_defaults(func=command_extract)

    dump = sub.add_parser("dump", help="copy a range of the virtual disc")
    dump.add_argument("image")
    dump.add_argument("--offset", required=True, type=lambda v: int(v, 0))
    dump.add_argument("--length", required=True, type=lambda v: int(v, 0))
    dump.add_argument("--out", required=True)
    dump.set_defaults(func=command_dump)

    args = parser.parse_args(argv)
    try:
        return args.func(args) or 0
    except WbfsError as error:
        print(f"wbfs: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
