# SPDX-License-Identifier: GPL-2.0-or-later
"""Tests for tools/wbfs.py on a WBFS image built here with a made-up key."""

import hashlib
import io
import os
import shutil
import struct
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

import wad as wadtool
import wbfs

FAKE_COMMON_KEY = bytes(range(0x10, 0x20))  # not a real key
WRONG_KEY = bytes(range(0x80, 0x90))
TITLE_KEY = bytes(range(0xA0, 0xB0))
TITLE_ID = 0x0001000054455354  # 00010000-"TEST"
GAME_ID = b"TEST01"
BLOCK = 0x200000
DATA = 0x7C00
CLUSTERS = 8


def make_plain():
    """The decrypted partition: boot header, bi2, apploader, DOL and FST."""
    plain = bytearray(CLUSTERS * DATA)
    boot = bytearray(0x440)
    boot[0:6] = GAME_ID
    struct.pack_into(">I", boot, 0x18, 0x5D1C9EA3)
    struct.pack_into(">I", boot, 0x420, 0x3000 >> 2)  # DOL
    struct.pack_into(">I", boot, 0x424, 0x4000 >> 2)  # FST
    struct.pack_into(">I", boot, 0x428, 0x100 >> 2)   # FST size, in words
    plain[0:0x440] = boot

    apploader = bytearray(0x40)
    apploader[0:0x10] = b"2001/01/01      "
    struct.pack_into(">I", apploader, 0x10, 0x81200000)  # entry
    struct.pack_into(">I", apploader, 0x14, 0x20)        # body size
    struct.pack_into(">I", apploader, 0x18, 0)           # trailer size
    apploader[0x20:0x40] = bytes(range(0x20))
    plain[0x2440:0x2480] = apploader

    dol = bytearray(0x120)
    struct.pack_into(">I", dol, 0x00, 0x100)             # text 0 file offset
    struct.pack_into(">I", dol, 0x48, 0x80004000)        # text 0 address
    struct.pack_into(">I", dol, 0x90, 0x20)              # text 0 size
    struct.pack_into(">I", dol, 0xE0, 0x80004000)        # entry point
    dol[0x100:0x120] = b"\x60\x00\x00\x00" * 8
    plain[0x3000:0x3120] = dol

    fst = bytearray(0x100)
    fst[0:4] = b"TEST"
    plain[0x4000:0x4100] = fst
    for i in range(0x4100, len(plain)):
        plain[i] = (i * 7) & 0xFF
    return bytes(plain)


def make_clusters(plain):
    """Encrypt the plaintext partition and build its H0/H1/H2 and H3 table."""
    h0_tables = []
    for cluster in range(CLUSTERS):
        block = plain[cluster * DATA:(cluster + 1) * DATA]
        h0_tables.append([hashlib.sha1(block[i * 0x400:(i + 1) * 0x400]).digest()
                          for i in range(31)])
    h1_table = [hashlib.sha1(b"".join(h0)).digest() for h0 in h0_tables]
    h2_table = [hashlib.sha1(b"".join(h1_table)).digest()] + [bytes(20)] * 7
    h3_entry = hashlib.sha1(b"".join(h2_table)).digest()

    raw = bytearray()
    for cluster in range(CLUSTERS):
        hashes = bytearray(0x400)
        hashes[0x000:0x26C] = b"".join(h0_tables[cluster])
        hashes[0x280:0x320] = b"".join(h1_table)
        hashes[0x340:0x3E0] = b"".join(h2_table)
        encrypted_hashes = wadtool.aes_cbc(TITLE_KEY, bytes(16), bytes(hashes),
                                           encrypt=True, pure=True)
        data = plain[cluster * DATA:(cluster + 1) * DATA]
        encrypted_data = wadtool.aes_cbc(TITLE_KEY, encrypted_hashes[0x3D0:0x3E0],
                                         data, encrypt=True, pure=True)
        raw += encrypted_hashes + encrypted_data
    return bytes(raw), h3_entry


def make_ticket():
    ticket = bytearray(0x2A4)
    struct.pack_into(">I", ticket, 0, 0x10001)
    struct.pack_into(">Q", ticket, wbfs.TIK_TITLE_ID, TITLE_ID)
    iv = TITLE_ID.to_bytes(8, "big") + bytes(8)
    ticket[wbfs.TIK_TITLE_KEY:wbfs.TIK_TITLE_KEY + 16] = wadtool.aes_cbc(
        FAKE_COMMON_KEY, iv, TITLE_KEY, encrypt=True, pure=True)
    ticket[0x1F1] = 0
    return bytes(ticket)


def make_tmd(content_size, h3_entry):
    tmd = bytearray(0x1E4 + 36)
    struct.pack_into(">I", tmd, 0, 0x10001)
    struct.pack_into(">Q", tmd, wbfs.TMD_IOS, 0x0000000100000038)  # IOS 56
    struct.pack_into(">Q", tmd, wbfs.TMD_TITLE_ID, TITLE_ID)
    struct.pack_into(">I", tmd, wbfs.TMD_TITLE_TYPE, 1)
    struct.pack_into(">H", tmd, wbfs.TMD_GROUP, 0x3031)
    struct.pack_into(">HHHH", tmd, wbfs.TMD_VERSION, 0, 1, 0, 0)
    struct.pack_into(">IHHQ", tmd, wbfs.TMD_CONTENTS, 0, 0, 3, content_size)
    tmd[wbfs.TMD_CONTENTS + 16:wbfs.TMD_CONTENTS + 36] = h3_entry
    return bytes(tmd)


def make_partition():
    plain = make_plain()
    raw, h3_entry = make_clusters(plain)
    ticket = make_ticket()
    h3_table = bytearray(0x18000)
    h3_table[0:20] = h3_entry
    tmd = make_tmd(len(plain), hashlib.sha1(h3_table).digest())

    header = bytearray(0x2C0)
    header[0:0x2A4] = ticket
    struct.pack_into(">I", header, 0x2A4, len(tmd))
    struct.pack_into(">I", header, 0x2A8, 0x2C0 >> 2)
    struct.pack_into(">I", header, 0x2AC, 0xA00)
    struct.pack_into(">I", header, 0x2B0, 0x4E0 >> 2)
    struct.pack_into(">I", header, 0x2B4, 0x8000 >> 2)
    struct.pack_into(">I", header, 0x2B8, 0x20000 >> 2)
    struct.pack_into(">I", header, 0x2BC, len(raw) >> 2)

    partition = bytearray(0x20000 + len(raw))
    partition[0:0x2C0] = header
    partition[0x2C0:0x2C0 + len(tmd)] = tmd
    partition[0x8000:0x8000 + len(h3_table)] = h3_table
    partition[0x20000:] = raw
    return bytes(partition)


def make_disc():
    partition = make_partition()
    disc = bytearray(2 * BLOCK)
    disc[0:6] = GAME_ID
    struct.pack_into(">I", disc, 0x18, 0x5D1C9EA3)
    disc[0x20:0x20 + 9] = b"TEST DISC"
    disc[0x60] = 0
    disc[0x61] = 0
    struct.pack_into(">II", disc, 0x40000, 1, 0x40020 >> 2)
    struct.pack_into(">II", disc, 0x40020, 0x200000 >> 2, 0)
    struct.pack_into(">I", disc, 0x4E000, 2)  # Europe
    disc[0x200000:0x200000 + len(partition)] = partition
    return bytes(disc)


def make_wbfs(path, disc, maps=(1, 2)):
    blocks = 3
    data = bytearray(blocks * BLOCK)
    struct.pack_into(">4sI", data, 0, b"WBFS", blocks * BLOCK // 512)
    data[8] = 9
    data[9] = 21
    data[0x0C] = 1
    data[0x200:0x300] = disc[0:0x100]
    for block, file_block in enumerate(maps):
        struct.pack_into(">H", data, 0x300 + block * 2, file_block)
    data[BLOCK:2 * BLOCK] = disc[0:BLOCK]
    data[2 * BLOCK:3 * BLOCK] = disc[BLOCK:2 * BLOCK]
    with open(path, "wb") as file:
        file.write(data)


class WbfsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.image = os.path.join(cls.tmp.name, "test.wbfs")
        make_wbfs(cls.image, make_disc())
        cls.key = os.path.join(cls.tmp.name, "key16.bin")
        with open(cls.key, "wb") as file:
            file.write(FAKE_COMMON_KEY)
        cls.wrong_key = os.path.join(cls.tmp.name, "wrong.bin")
        with open(cls.wrong_key, "wb") as file:
            file.write(WRONG_KEY)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_tool(self, *argv):
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            code = wbfs.main(list(argv))
        return code, out.getvalue(), err.getvalue()

    def test_info_needs_no_key(self):
        code, out, _ = self.run_tool("info", self.image)
        self.assertEqual(code, 0)
        self.assertIn("TEST01", out)
        self.assertIn("IOS 56", out)
        self.assertIn("0001000054455354", out)
        self.assertIn("match", out)
        self.assertIn("sparse holes    none", out)

    def test_sparse_block_reads_as_zero(self):
        blob = wbfs.Blob(self.image)
        try:
            self.assertEqual(blob.read(2 * BLOCK, 0x100), bytes(0x100))
            self.assertEqual(blob.read(0, 6), GAME_ID)
        finally:
            blob.close()

    def test_extract_boot_files(self):
        out = os.path.join(self.tmp.name, "extract")
        code, text, err = self.run_tool("extract", self.image, "--key", self.key,
                                        "--out", out, "--pure")
        self.assertEqual(code, 0, err)
        with open(os.path.join(out, "boot.bin"), "rb") as file:
            boot = file.read()
        self.assertEqual(boot[0:6], GAME_ID)
        self.assertEqual(wbfs.be32(boot, 0x420) << 2, 0x3000)
        self.assertEqual(wbfs.be32(boot, 0x424) << 2, 0x4000)
        self.assertEqual(wbfs.be32(boot, 0x428) << 2, 0x100)
        with open(os.path.join(out, "apploader.img"), "rb") as file:
            apploader = file.read()
        self.assertEqual(len(apploader), 0x40)
        self.assertEqual(wbfs.be32(apploader, 0x10), 0x81200000)
        with open(os.path.join(out, "main.dol"), "rb") as file:
            dol = file.read()
        self.assertEqual(len(dol), 0x120)
        self.assertEqual(wbfs.be32(dol, 0xE0), 0x80004000)
        self.assertIn("text0", text)
        with open(os.path.join(out, "fst.bin"), "rb") as file:
            fst = file.read()
        self.assertEqual(len(fst), 0x100)
        self.assertEqual(fst[:4], b"TEST")

    def test_verify_hashes(self):
        code, text, err = self.run_tool("verify", self.image, "--key", self.key,
                                        "--all", "--pure")
        self.assertEqual(code, 0, err)
        self.assertIn("cluster(s) verified", text)

    def test_verify_detects_a_bad_block(self):
        bad = os.path.join(self.tmp.name, "bad.wbfs")
        shutil.copyfile(self.image, bad)
        with open(bad, "r+b") as file:
            file.seek(2 * BLOCK + 0x20000 + 0x400 + 0x10)
            byte = file.read(1)
            file.seek(-1, os.SEEK_CUR)
            file.write(bytes([byte[0] ^ 0xFF]))
        code, out, _ = self.run_tool("verify", bad, "--key", self.key, "--all", "--pure")
        self.assertNotEqual(code, 0)
        self.assertIn("failed", out)

    def test_wrong_key_is_rejected(self):
        out = os.path.join(self.tmp.name, "wrong")
        code, _, err = self.run_tool("extract", self.image, "--key", self.wrong_key,
                                     "--out", out, "--pure")
        self.assertNotEqual(code, 0)
        self.assertIn("cluster 0", err)

    def test_missing_runs(self):
        path = os.path.join(self.tmp.name, "hole.wbfs")
        make_wbfs(path, make_disc())
        blob = wbfs.Blob(path)
        try:
            self.assertEqual(blob.missing_runs(0, 2), [(2, 2)])
            blob.wlba[1] = 0
            self.assertEqual(blob.missing_runs(0, 2), [(1, 2)])
        finally:
            blob.close()


if __name__ == "__main__":
    unittest.main()
