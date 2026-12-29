# SPDX-License-Identifier: GPL-2.0-or-later
"""Tests for tools/sd_style.py, with small programs made here."""
import pathlib
import struct
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import sd_style  # noqa: E402

BLR = 0x4E800020
NOP = 0x60000000
# Encodings from the PowerPC architecture (D and M forms).
READY_ANDIS = 29 << 26 | 3 << 21 | 31 << 16 | 0x0001  # andis. r31,r3,1
SDHC_ANDIS = 29 << 26 | 3 << 21 | 0 << 16 | 0x0010  # andis. r0,r3,16
SDHC_RLWINM = 21 << 26 | 3 << 21 | 0 << 16 | 12 << 11 | 31 << 6 | 31 << 1  # extrwi r0,r3,1,11
READ = [0x39000200, 0x38600012, NOP, BLR]  # li r8,512; li r3,18


def dol(words, text=b"/dev/sdio/slot0\0"):
    code = struct.pack(f">{len(words)}I", *words)
    head = [0] * 64
    head[0], head[18], head[36] = 0x100, 0x80004000, len(code)
    return struct.pack(">64I", *head) + code + text


def elf(words):
    code = struct.pack(f">{len(words)}I", *words)
    head = b"\x7fELF\x01\x02\x01" + bytes(9) + struct.pack(
        ">HHIIIIIHHHHHH", 2, 20, 1, 0x80004000, 52, 0, 0, 52, 32, 1, 0, 0, 0)
    part = struct.pack(">8I", 1, 84, 0x80004000, 0x80004000, len(code), len(code), 5, 4)
    return head + part + code + b"/dev/sdio/slot0\0"


class SdStyle(unittest.TestCase):
    def style(self, data):
        return sd_style.classify(data)[0]

    def test_old_start_up_never_looks_at_sdhc(self):
        self.assertEqual(self.style(dol(READ + [READY_ANDIS, NOP, BLR])), "old")

    def test_new_start_up_looks_at_both(self):
        for sdhc in (SDHC_ANDIS, SDHC_RLWINM):
            self.assertEqual(self.style(dol(READ + [READY_ANDIS, NOP, sdhc, BLR])), "new")

    def test_sdhc_test_after_the_return_counts(self):
        self.assertEqual(self.style(dol(READ + [READY_ANDIS, BLR, NOP, SDHC_ANDIS, BLR])), "new")

    def test_same_bit_far_from_the_driver_is_ignored(self):
        self.assertEqual(self.style(dol(READ + [NOP] * 4000 + [READY_ANDIS, BLR])), "?")

    def test_program_without_a_card_driver(self):
        self.assertEqual(self.style(dol(READ + [READY_ANDIS, BLR], b"nothing")), "none")

    def test_elf(self):
        self.assertEqual(self.style(elf(READ + [READY_ANDIS, BLR])), "old")

    def test_damaged_file_is_an_error(self):
        broken = bytearray(dol(READ))
        broken[0x90:0x94] = struct.pack(">I", 0x7FFFFFFF)
        with self.assertRaises(ValueError):
            sd_style.classify(bytes(broken))


if __name__ == "__main__":
    unittest.main()
