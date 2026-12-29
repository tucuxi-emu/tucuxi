#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Tell how a Wii program decides whether the SD card is an SDHC card.

libogc asks IOS for the card's status. If the card is already set up
(bit 0x00010000), old versions (1.7.0) take it for a small card, which is
addressed in bytes, and never look at the SDHC bit (0x00100000). Later ones
look at both. An SDHC card that says it is set up is then read at the wrong
place by the old ones.

This looks for that code in a program, without running it:

  old    tests "set up" but not "SDHC" in the card's start-up
  new    tests both
  none   has no SD card driver of libogc's kind
  ?      has one, but its start-up was not recognised

    tools/sd_style.py <file.dol|file.elf|folder> ...

Folders are searched for .dol and .elf files.
"""
import os
import re
import struct
import sys

DEVICE = b"/dev/sdio/slot0"
CARD_READY = 0x00010000
CARD_SDHC = 0x00100000
BLR = 0x4E800020
# The start-up lies near the function that sends the read command.
NEAR = 0x1800


def sections(data):
    """The program's code as [(address, words)], from a DOL or an ELF file."""
    parts = []
    if data[:4] == b"\x7fELF":
        if len(data) < 52 or data[4:6] != b"\x01\x02":
            raise ValueError("not a 32-bit big-endian ELF file")
        offset, size, count = (struct.unpack_from(">I", data, 28)[0],
                               *struct.unpack_from(">HH", data, 42))
        for i in range(count):
            kind, start, address, _, length, _, flags, _ = struct.unpack_from(
                ">8I", data, offset + i * size)
            if kind == 1 and flags & 1:
                parts.append((address, data[start:start + length]))
    else:
        if len(data) < 0x100:
            raise ValueError("too short for a DOL file")
        head = struct.unpack_from(">54I", data)
        for i in range(7):
            start, address, length = head[i], head[18 + i], head[36 + i]
            if length:
                if start < 0x100 or start + length > len(data):
                    raise ValueError("not a DOL file")
                parts.append((address, data[start:start + length]))
    return [(address, struct.unpack(f">{len(code) // 4}I", code[:len(code) // 4 * 4]))
            for address, code in parts]


def tested_bit(word):
    """The single bit of a register that this instruction picks out, or 0."""
    op = word >> 26
    if op == 29:  # andis.
        mask = (word & 0xFFFF) << 16
        return mask if mask & (mask - 1) == 0 else 0
    if op == 21:  # rlwinm: rotate left, then keep bits mb to me
        shift, mb, me = word >> 11 & 31, word >> 6 & 31, word >> 1 & 31
        if mb == me:
            return 1 << ((31 - mb - shift) % 32)
    return 0


def is_li(word, value):
    return word >> 26 == 14 and word >> 16 & 31 == 0 and word & 0xFFFF == value


def read_commands(words):
    """Places that send SD command 18 (read blocks) with 512-byte blocks."""
    return [i for i, word in enumerate(words)
            if word == 0x38600012  # li r3,18
            and any(is_li(w, 512) for w in words[max(0, i - 14):i + 14])]


def function_at(words, i):
    """The bounds of the function that holds instruction i."""
    start = i
    while start > 0 and words[start - 1] != BLR:
        start -= 1
    end = i
    while end < len(words) - 1 and words[end] != BLR:
        end += 1
    return start, end + 1


def classify(data):
    """Return (style, evidence) for a program's bytes."""
    if DEVICE not in data:
        return "none", ""
    found = []
    for address, words in sections(data):
        reads = read_commands(words)
        for i in range(len(words)):
            if tested_bit(words[i]) != CARD_READY:
                continue
            if not any(abs(i - r) * 4 <= NEAR for r in reads):
                continue
            start, _ = function_at(words, i)
            # The cold path follows the function's return, so look past it.
            sdhc = [j for j in range(start, min(len(words), i + 400))
                    if tested_bit(words[j]) == CARD_SDHC]
            found.append((address + i * 4, address + sdhc[0] * 4 if sdhc else None))
    if not found:
        return "?", "start-up not recognised"
    old = [ready for ready, sdhc in found if sdhc is None]
    if len(old) == len(found):
        return "old", f"set-up test at {old[0]:08X}, no SDHC test"
    ready, sdhc = next(pair for pair in found if pair[1] is not None)
    return "new", f"set-up test at {ready:08X}, SDHC test at {sdhc:08X}"


def library(data):
    match = re.search(rb"libOGC Release '?v?([0-9.]+)", data)
    return match.group(1).decode() if match else "-"


def programs(paths):
    for path in paths:
        if not os.path.isdir(path):
            yield path
            continue
        for folder, folders, names in os.walk(path):
            folders.sort()
            for name in sorted(names):
                if name.lower().endswith((".dol", ".elf")) and not name.startswith("._"):
                    yield os.path.join(folder, name)


def main(arguments):
    if not arguments or arguments[0] in ("-h", "--help"):
        print(__doc__.strip())
        return 0 if arguments else 2
    failed = False
    for path in programs(arguments):
        try:
            with open(path, "rb") as file:
                data = file.read()
            style, evidence = classify(data)
        except (OSError, ValueError, struct.error) as error:
            print(f"error {path}: {error}", file=sys.stderr)
            failed = True
            continue
        print(f"{style:5} libogc {library(data):7} {path}  {evidence}".rstrip())
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
