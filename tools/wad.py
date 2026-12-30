#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Show a WAD's metadata, or install its title into a host NAND directory.

A WAD packs one title: a certificate chain, a ticket, a TMD and the title's
encrypted contents. Installing does what the Wii's ES module does, into the
host-backed NAND that vIOS serves (ADR 0005):

    /ticket/<hi>/<lo>.tik                  the ticket
    /title/<hi>/<lo>/content/title.tmd     the TMD
    /title/<hi>/<lo>/content/<id>.app      each normal content, decrypted
    /shared1/<n>.app, /shared1/content.map each shared content, by SHA-1
    /title/<hi>/<lo>/data/                 the title's save directory

Every content is checked against the SHA-1 in the TMD, so a wrong key or a
damaged WAD is an error, not a broken install.

The common key is never part of this tool or the repository. It is read at
run time from a file the user dumped from their own console: a Wii U OTP
dump (otp.bin, 1024 bytes), BootMii's keys.bin, or a raw 16-byte key.

Formats, from WiiBrew: "WAD files", "Ticket", "Title metadata",
"/shared1/content.map", and WiiUBrew "OTP" for the Wii common key's place in
the Wii U OTP (bank 0, offset 0x014).

Usage:
    wad.py info  <file.wad>
    wad.py install <file.wad> --key <otp.bin|keys.bin|key16.bin> --nand <dir>
"""

import argparse
import hashlib
import os
import struct
import sys

WAD_HEADER = struct.Struct(">IHHIIIIII")
OTP_COMMON_KEY = 0x014      # Wii U OTP, bank 0 (Wii): after boot1's SHA-1
OTP_OTHER_KEYS = (0x348, 0x0D0)  # the Korean key, and Wii mode's
KEYS_BIN_COMMON_KEY = 0x114  # BootMii keys.bin: 0x100 text header, then the same layout
CONTENT_SHARED = 0x8000      # TMD content type bit: the content lives in /shared1

# Ticket and TMD field offsets (signed blob: 4-byte type, 0x100 signature,
# 0x3C padding, then the body at 0x140).
TIK_TITLE_KEY = 0x1BF
TIK_TITLE_ID = 0x1DC
TMD_IOS = 0x184
TMD_TITLE_ID = 0x18C
TMD_TITLE_TYPE = 0x194
TMD_GROUP = 0x198
TMD_VERSION = 0x1DC
TMD_COUNT = 0x1DE
TMD_BOOT = 0x1E0
TMD_CONTENTS = 0x1E4
TMD_CONTENT_SIZE = 0x24


class WadError(Exception):
    pass


# ---------------------------------------------------------------------------
# AES-128-CBC. The `cryptography` package is used when installed; otherwise a
# small table-driven implementation of FIPS-197 (slow, but enough for tests
# and for occasional installs).


def _gf_mul(a, b):
    result = 0
    while b:
        if b & 1:
            result ^= a
        a = ((a << 1) ^ 0x11B) if a & 0x80 else a << 1
        b >>= 1
    return result


def _make_sbox():
    sbox = [0] * 256
    for x in range(256):
        inv = 0 if x == 0 else next(y for y in range(1, 256) if _gf_mul(x, y) == 1)
        s = inv
        for shift in range(1, 5):
            s ^= ((inv << shift) | (inv >> (8 - shift))) & 0xFF
        sbox[x] = s ^ 0x63
    inv_sbox = [0] * 256
    for i, s in enumerate(sbox):
        inv_sbox[s] = i
    return sbox, inv_sbox


_SBOX = None
_INV_SBOX = None


def _tables():
    global _SBOX, _INV_SBOX
    if _SBOX is None:
        _SBOX, _INV_SBOX = _make_sbox()
    return _SBOX, _INV_SBOX


def _expand_key(key):
    sbox, _ = _tables()
    words = [list(key[i:i + 4]) for i in range(0, 16, 4)]
    rcon = 1
    for i in range(4, 44):
        temp = list(words[i - 1])
        if i % 4 == 0:
            temp = [sbox[b] for b in temp[1:] + temp[:1]]
            temp[0] ^= rcon
            rcon = _gf_mul(rcon, 2)
        words.append([a ^ b for a, b in zip(words[i - 4], temp)])
    return [sum(words[r * 4:r * 4 + 4], []) for r in range(11)]


def _encrypt_block(rounds, block):
    sbox, _ = _tables()
    s = [b ^ k for b, k in zip(block, rounds[0])]
    for r in range(1, 11):
        s = [sbox[b] for b in s]
        s = [s[(i + 4 * (i % 4)) % 16] for i in range(16)]  # ShiftRows
        if r != 10:
            mixed = []
            for c in range(4):
                a = s[c * 4:c * 4 + 4]
                mixed += [
                    _gf_mul(a[0], 2) ^ _gf_mul(a[1], 3) ^ a[2] ^ a[3],
                    a[0] ^ _gf_mul(a[1], 2) ^ _gf_mul(a[2], 3) ^ a[3],
                    a[0] ^ a[1] ^ _gf_mul(a[2], 2) ^ _gf_mul(a[3], 3),
                    _gf_mul(a[0], 3) ^ a[1] ^ a[2] ^ _gf_mul(a[3], 2),
                ]
            s = mixed
        s = [b ^ k for b, k in zip(s, rounds[r])]
    return bytes(s)


def _decrypt_block(rounds, block):
    _, inv_sbox = _tables()
    s = [b ^ k for b, k in zip(block, rounds[10])]
    for r in range(9, -1, -1):
        s = [s[(i - 4 * (i % 4)) % 16] for i in range(16)]  # InvShiftRows
        s = [inv_sbox[b] for b in s]
        s = [b ^ k for b, k in zip(s, rounds[r])]
        if r != 0:
            mixed = []
            for c in range(4):
                a = s[c * 4:c * 4 + 4]
                mixed += [
                    _gf_mul(a[0], 14) ^ _gf_mul(a[1], 11) ^ _gf_mul(a[2], 13) ^ _gf_mul(a[3], 9),
                    _gf_mul(a[0], 9) ^ _gf_mul(a[1], 14) ^ _gf_mul(a[2], 11) ^ _gf_mul(a[3], 13),
                    _gf_mul(a[0], 13) ^ _gf_mul(a[1], 9) ^ _gf_mul(a[2], 14) ^ _gf_mul(a[3], 11),
                    _gf_mul(a[0], 11) ^ _gf_mul(a[1], 13) ^ _gf_mul(a[2], 9) ^ _gf_mul(a[3], 14),
                ]
            s = mixed
    return bytes(s)


def _xor(a, b):
    return bytes(x ^ y for x, y in zip(a, b))


def _pure_cbc(key, iv, data, encrypt):
    if len(data) % 16:
        raise WadError("AES-CBC data is not a whole number of blocks")
    rounds = _expand_key(key)
    out = bytearray()
    prev = iv
    for i in range(0, len(data), 16):
        block = data[i:i + 16]
        if encrypt:
            prev = _encrypt_block(rounds, _xor(block, prev))
            out += prev
        else:
            out += _xor(_decrypt_block(rounds, block), prev)
            prev = block
    return bytes(out)


def aes_cbc(key, iv, data, encrypt=False, pure=False):
    """AES-128-CBC without padding. `pure` forces the built-in implementation."""
    if not pure:
        try:
            from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
        except ImportError:
            pure = True
    if pure:
        return _pure_cbc(key, iv, data, encrypt)
    cipher = Cipher(algorithms.AES(key), modes.CBC(iv))
    op = cipher.encryptor() if encrypt else cipher.decryptor()
    return op.update(data) + op.finalize()


# ---------------------------------------------------------------------------
# WAD parsing.


def align(value, alignment=0x40):
    return (value + alignment - 1) & ~(alignment - 1)


class Content:
    def __init__(self, entry):
        self.id, self.index, self.type, self.size = struct.unpack(">IHHQ", entry[:16])
        self.sha1 = entry[16:36]

    @property
    def shared(self):
        return bool(self.type & CONTENT_SHARED)


class Wad:
    def __init__(self, data):
        if len(data) < WAD_HEADER.size:
            raise WadError("file is too small to be a WAD")
        (header, kind, _, cert_size, _, tik_size, tmd_size, data_size,
         _) = WAD_HEADER.unpack(data[:WAD_HEADER.size])
        if header != 0x20 or kind not in (0x4973, 0x6962):  # "Is", "ib"
            raise WadError("not an installable WAD (bad header)")
        offset = align(align(header) + cert_size)
        self.ticket = data[offset:offset + tik_size]
        offset = align(offset + tik_size)
        self.tmd = data[offset:offset + tmd_size]
        self.data_offset = align(offset + tmd_size)
        self.data = data
        if len(self.ticket) < 0x2A4 or len(self.tmd) < TMD_CONTENTS:
            raise WadError("ticket or TMD is truncated")

        tmd = self.tmd
        self.ios = struct.unpack(">Q", tmd[TMD_IOS:TMD_IOS + 8])[0]
        self.title_id = struct.unpack(">Q", tmd[TMD_TITLE_ID:TMD_TITLE_ID + 8])[0]
        self.title_type = struct.unpack(">I", tmd[TMD_TITLE_TYPE:TMD_TITLE_TYPE + 4])[0]
        self.group = struct.unpack(">H", tmd[TMD_GROUP:TMD_GROUP + 2])[0]
        self.version, count, self.boot_index = struct.unpack(
            ">HHH", tmd[TMD_VERSION:TMD_VERSION + 6])
        end = TMD_CONTENTS + count * TMD_CONTENT_SIZE
        if len(tmd) < end:
            raise WadError("TMD content list is truncated")
        self.contents = [Content(tmd[TMD_CONTENTS + i * TMD_CONTENT_SIZE:
                                     TMD_CONTENTS + (i + 1) * TMD_CONTENT_SIZE])
                         for i in range(count)]
        ticket_title = struct.unpack(">Q", self.ticket[TIK_TITLE_ID:TIK_TITLE_ID + 8])[0]
        if ticket_title != self.title_id:
            raise WadError("ticket and TMD name different titles")

    def encrypted_contents(self):
        offset = self.data_offset
        for content in self.contents:
            size = align(content.size, 16)
            blob = self.data[offset:offset + size]
            if len(blob) != size:
                raise WadError(f"content {content.index} is truncated")
            yield content, blob
            offset = align(offset + size)

    def title_key(self, common_key, pure=False):
        iv = self.ticket[TIK_TITLE_ID:TIK_TITLE_ID + 8] + bytes(8)
        return aes_cbc(common_key, iv, self.ticket[TIK_TITLE_KEY:TIK_TITLE_KEY + 16], pure=pure)

    def decrypted_contents(self, common_key, pure=False):
        """Yield (content, plaintext), checking each against the TMD's SHA-1."""
        key = self.title_key(common_key, pure)
        for content, blob in self.encrypted_contents():
            iv = struct.pack(">H", content.index) + bytes(14)
            plain = aes_cbc(key, iv, blob, pure=pure)[:content.size]
            if hashlib.sha1(plain).digest() != content.sha1:
                raise WadError(f"content {content.index} does not match its TMD hash "
                               "(wrong common key, or a damaged WAD)")
            yield content, plain


def read_common_key(path, offset=None):
    """The Wii common key from an OTP dump, BootMii keys.bin or a raw key file."""
    with open(path, "rb") as f:
        blob = f.read()
    if offset is None:
        if len(blob) == 16:
            offset = 0
        elif blob.startswith(b"BackupMii"):
            offset = KEYS_BIN_COMMON_KEY
        elif len(blob) == 1024:
            offset = OTP_COMMON_KEY
        else:
            raise WadError("unrecognised key file: expected otp.bin, keys.bin or 16 bytes")
    key = blob[offset:offset + 16]
    if len(key) != 16:
        raise WadError("key file is too short")
    return key


def find_common_key(wad, path):
    """The key in `path` that the WAD was made for.

    The ticket has a number for it, but WADs that were packed again have
    anything in its place. The smallest content's hash tells instead.
    """
    keys = [read_common_key(path)]
    if os.path.getsize(path) == 1024:
        keys += [read_common_key(path, offset) for offset in OTP_OTHER_KEYS]
    content, blob = min((c for c in wad.encrypted_contents() if c[0].size),
                        key=lambda c: c[0].size)
    iv = struct.pack(">H", content.index) + bytes(14)
    for key in keys:
        plain = aes_cbc(wad.title_key(key), iv, blob)[:content.size]
        if hashlib.sha1(plain).digest() == content.sha1:
            return key
    return keys[0]  # installing says what is wrong


# ---------------------------------------------------------------------------
# Installing.


def _hex(value):
    return f"{value:08x}"


def _write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def _shared_name(nand, sha1):
    """The /shared1 file for a content hash, adding it to content.map if new."""
    map_path = os.path.join(nand, "shared1", "content.map")
    entries = b""
    if os.path.exists(map_path):
        with open(map_path, "rb") as f:
            entries = f.read()
    for i in range(0, len(entries) - 27, 28):
        if entries[i + 8:i + 28] == sha1:
            return entries[i:i + 8].decode("ascii"), False
    name = f"{len(entries) // 28:08x}"
    _write(map_path, entries + name.encode("ascii") + sha1)
    return name, True


def install(wad, common_key, nand, pure=False):
    """Install every content; returns the list of files written, relative to nand."""
    hi, lo = _hex(wad.title_id >> 32), _hex(wad.title_id & 0xFFFFFFFF)
    title_dir = os.path.join(nand, "title", hi, lo)
    written = []
    # Decrypt and check everything before writing anything.
    plain = list(wad.decrypted_contents(common_key, pure))
    for content, data in plain:
        if content.shared:
            name, new = _shared_name(nand, content.sha1)
            path = os.path.join(nand, "shared1", name + ".app")
            if new:
                _write(path, data)
        else:
            path = os.path.join(title_dir, "content", _hex(content.id) + ".app")
            _write(path, data)
        written.append(os.path.relpath(path, nand))
    _write(os.path.join(title_dir, "content", "title.tmd"), wad.tmd)
    _write(os.path.join(nand, "ticket", hi, lo + ".tik"), wad.ticket)
    os.makedirs(os.path.join(title_dir, "data"), exist_ok=True)
    return written


def describe(wad):
    code = (wad.title_id & 0xFFFFFFFF).to_bytes(4, "big").decode("ascii", "replace")
    lines = [
        f"title {wad.title_id >> 32:08X}-{wad.title_id & 0xFFFFFFFF:08X} ({code}) "
        f"version {wad.version} type 0x{wad.title_type:X} group 0x{wad.group:04X}",
        f"requires IOS{wad.ios & 0xFFFFFFFF}",
        f"{len(wad.contents)} contents, boot index {wad.boot_index}",
    ]
    for c in wad.contents:
        mark = "  <- boot" if c.index == wad.boot_index else ""
        lines.append(f"  {c.index}: id {c.id:08x} {'shared' if c.shared else 'normal'} "
                     f"{c.size} bytes{mark}")
    return "\n".join(lines)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    info = sub.add_parser("info", help="print the WAD's metadata (no key needed)")
    info.add_argument("wad")
    inst = sub.add_parser("install", help="install the title into a NAND directory")
    inst.add_argument("wad")
    inst.add_argument("--key", required=True,
                      help="otp.bin, BootMii keys.bin or a 16-byte key file")
    inst.add_argument("--nand", required=True, help="NAND root directory")
    args = parser.parse_args(argv)

    try:
        with open(args.wad, "rb") as f:
            wad = Wad(f.read())
        print(describe(wad))
        if args.command == "install":
            written = install(wad, find_common_key(wad, args.key), args.nand)
            print(f"installed {len(written)} contents into {args.nand}")
    except (OSError, WadError) as error:
        print(f"wad.py: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
