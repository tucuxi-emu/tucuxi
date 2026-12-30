# SPDX-License-Identifier: GPL-2.0-or-later
"""Tests for tools/wad.py on a WAD built here with a made-up key."""

import hashlib
import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

import wad as wadtool

FAKE_COMMON_KEY = bytes(range(0x10, 0x20))  # not a real key
TITLE_KEY = bytes(range(0xA0, 0xB0))
TITLE_ID = 0x0001000154455354  # 00010001-"TEST"


def build_wad(contents, boot_index, common_key=FAKE_COMMON_KEY):
    """contents: list of (content id, index, type, plaintext)."""
    align = wadtool.align
    ticket = bytearray(0x2A4)
    struct.pack_into(">I", ticket, 0, 0x10001)
    struct.pack_into(">Q", ticket, wadtool.TIK_TITLE_ID, TITLE_ID)
    iv = struct.pack(">Q", TITLE_ID) + bytes(8)
    ticket[wadtool.TIK_TITLE_KEY:wadtool.TIK_TITLE_KEY + 16] = wadtool.aes_cbc(
        common_key, iv, TITLE_KEY, encrypt=True, pure=True)

    tmd = bytearray(wadtool.TMD_CONTENTS + len(contents) * wadtool.TMD_CONTENT_SIZE)
    struct.pack_into(">I", tmd, 0, 0x10001)
    struct.pack_into(">Q", tmd, wadtool.TMD_IOS, 0x0000000100000037)
    struct.pack_into(">Q", tmd, wadtool.TMD_TITLE_ID, TITLE_ID)
    struct.pack_into(">I", tmd, wadtool.TMD_TITLE_TYPE, 1)
    struct.pack_into(">HHH", tmd, wadtool.TMD_VERSION, 3, len(contents), boot_index)
    blobs = bytearray()
    for n, (cid, index, ctype, plain) in enumerate(contents):
        entry = wadtool.TMD_CONTENTS + n * wadtool.TMD_CONTENT_SIZE
        struct.pack_into(">IHHQ", tmd, entry, cid, index, ctype, len(plain))
        tmd[entry + 16:entry + 36] = hashlib.sha1(plain).digest()
        padded = plain + bytes(align(len(plain), 16) - len(plain))
        blobs += wadtool.aes_cbc(TITLE_KEY, struct.pack(">H", index) + bytes(14), padded,
                                 encrypt=True, pure=True)
        blobs += bytes(align(len(blobs)) - len(blobs))

    certs = bytes(0x100)
    header = wadtool.WAD_HEADER.pack(0x20, 0x4973, 0, len(certs), 0, len(ticket), len(tmd),
                                     len(blobs), 0)
    out = bytearray(header)
    for part in (certs, bytes(ticket), bytes(tmd), bytes(blobs)):
        out += bytes(align(len(out)) - len(out))
        out += part
    return bytes(out)


CONTENTS = [
    (0x00000000, 0, 0x0001, b"banner" * 7),
    (0x00000005, 1, 0x8001, b"shared library" * 9),
    (0x00000002, 2, 0x0001, b"\x00\x00\x01\x00boot program" * 5),
]


class AesTest(unittest.TestCase):
    def test_fips197_vector(self):
        key = bytes(range(16))
        plain = bytes.fromhex("00112233445566778899aabbccddeeff")
        cipher = bytes.fromhex("69c4e0d86a7b0430d8cdb78070b4c55a")
        self.assertEqual(wadtool.aes_cbc(key, bytes(16), plain, encrypt=True, pure=True), cipher)
        self.assertEqual(wadtool.aes_cbc(key, bytes(16), cipher, pure=True), plain)

    def test_cbc_matches_the_library_when_installed(self):
        data = bytes(range(64))
        iv = bytes(range(16, 32))
        pure = wadtool.aes_cbc(FAKE_COMMON_KEY, iv, data, encrypt=True, pure=True)
        self.assertEqual(wadtool.aes_cbc(FAKE_COMMON_KEY, iv, pure), data)
        self.assertEqual(wadtool.aes_cbc(FAKE_COMMON_KEY, iv, data, encrypt=True), pure)


class WadTest(unittest.TestCase):
    def test_metadata(self):
        wad = wadtool.Wad(build_wad(CONTENTS, boot_index=2))
        self.assertEqual(wad.title_id, TITLE_ID)
        self.assertEqual(wad.ios & 0xFFFFFFFF, 55)
        self.assertEqual(wad.version, 3)
        self.assertEqual(wad.boot_index, 2)
        self.assertEqual([c.shared for c in wad.contents], [False, True, False])
        self.assertIn("(TEST)", wadtool.describe(wad))

    def test_install_lays_out_the_title_like_es(self):
        wad = wadtool.Wad(build_wad(CONTENTS, boot_index=2))
        with tempfile.TemporaryDirectory() as nand:
            written = wadtool.install(wad, FAKE_COMMON_KEY, nand, pure=True)
            title = os.path.join(nand, "title", "00010001", "54455354")
            self.assertEqual(written, [
                os.path.join("title", "00010001", "54455354", "content", "00000000.app"),
                os.path.join("shared1", "00000000.app"),
                os.path.join("title", "00010001", "54455354", "content", "00000002.app"),
            ])
            for (_, _, _, plain), rel in zip(CONTENTS, written):
                with open(os.path.join(nand, rel), "rb") as f:
                    self.assertEqual(f.read(), plain)
            with open(os.path.join(nand, "shared1", "content.map"), "rb") as f:
                self.assertEqual(f.read(), b"00000000" + hashlib.sha1(CONTENTS[1][3]).digest())
            with open(os.path.join(title, "content", "title.tmd"), "rb") as f:
                self.assertEqual(f.read(), wad.tmd)
            with open(os.path.join(nand, "ticket", "00010001", "54455354.tik"), "rb") as f:
                self.assertEqual(f.read(), wad.ticket)
            self.assertTrue(os.path.isdir(os.path.join(title, "data")))

            # Installing again reuses the shared content instead of adding it twice.
            wadtool.install(wad, FAKE_COMMON_KEY, nand, pure=True)
            self.assertEqual(os.path.getsize(os.path.join(nand, "shared1", "content.map")), 28)

    def test_wrong_key_writes_nothing(self):
        wad = wadtool.Wad(build_wad(CONTENTS, boot_index=2))
        with tempfile.TemporaryDirectory() as nand:
            with self.assertRaises(wadtool.WadError):
                wadtool.install(wad, bytes(16), nand, pure=True)
            self.assertEqual(os.listdir(nand), [])

    def test_not_a_wad(self):
        with self.assertRaises(wadtool.WadError):
            wadtool.Wad(bytes(0x40))


class KeyFileTest(unittest.TestCase):
    def read(self, blob):
        with tempfile.NamedTemporaryFile(delete=False) as f:
            f.write(blob)
        try:
            return wadtool.read_common_key(f.name)
        finally:
            os.unlink(f.name)

    def test_formats(self):
        key = FAKE_COMMON_KEY
        self.assertEqual(self.read(key), key)
        otp = bytearray(1024)
        otp[0x14:0x24] = key
        self.assertEqual(self.read(bytes(otp)), key)
        keys_bin = bytearray(1024)
        keys_bin[:9] = b"BackupMii"
        keys_bin[0x114:0x124] = key
        self.assertEqual(self.read(bytes(keys_bin)), key)
        with self.assertRaises(wadtool.WadError):
            self.read(bytes(100))

    def test_finds_the_key_whatever_the_ticket_says(self):
        blob = bytearray(build_wad(CONTENTS, boot_index=2))
        ticket = wadtool.align(0x40 + 0x100)
        blob[ticket + 0x1F1] = 0x99  # packed again: not a key's number
        wad = wadtool.Wad(bytes(blob))
        for place in (0x014, 0x348, 0x0D0):
            otp = bytearray(range(256)) * 4
            otp[place:place + 16] = FAKE_COMMON_KEY
            with tempfile.TemporaryDirectory() as folder:
                path = os.path.join(folder, "otp.bin")
                with open(path, "wb") as f:
                    f.write(otp)
                self.assertEqual(wadtool.find_common_key(wad, path), FAKE_COMMON_KEY)


if __name__ == "__main__":
    unittest.main()
