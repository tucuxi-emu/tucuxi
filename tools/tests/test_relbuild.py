# SPDX-License-Identifier: GPL-2.0-or-later
"""Tests for tools/relbuild.py, the ELF to REL packer."""

import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

import relbuild


SHT_NULL = 0
SHT_PROGBITS = 1
SHT_SYMTAB = 2
SHT_RELA = 4
SHT_NOBITS = 8
SHF_ALLOC = 0x2
SHF_EXECINSTR = 0x4
SHF_WRITE = 0x1

R_PPC_ADDR16_HA = 6
R_PPC_REL24 = 10


def name_table(names):
    table = bytearray(b"\0")
    offsets = {}
    for name in names:
        offsets[name] = len(table)
        table.extend(name.encode() + b"\0")
    return bytes(table), offsets


def build_elf(sections):
    """Assemble a minimal big-endian ELF32 image.

    Each section is a dict with name, type, flags, addr, data, link, info,
    entsize. Symbol names refer to the string table of the symtab section.
    """
    names = ["", ".shstrtab"] + [section["name"] for section in sections]
    shstrtab, name_offsets = name_table(names)

    image = bytearray(52)
    offsets = []
    for section in sections:
        if section["type"] == SHT_NOBITS or not section["data"]:
            offsets.append(0)
            continue
        while len(image) % 4:
            image.append(0)
        offsets.append(len(image))
        image.extend(section["data"])
    while len(image) % 4:
        image.append(0)
    shstrtab_offset = len(image)
    image.extend(shstrtab)

    headers = [(0, SHT_NULL, 0, 0, 0, 0, 0, 0, 0, 0)]
    for section, offset in zip(sections, offsets):
        headers.append((name_offsets[section["name"]], section["type"],
                        section["flags"], section["addr"], offset,
                        len(section["data"]), section.get("link", 0),
                        section.get("info", 0), section.get("align", 4),
                        section.get("entsize", 0)))
    headers.append((name_offsets[".shstrtab"], 3, 0, 0, shstrtab_offset,
                    len(shstrtab), 0, 0, 1, 0))
    shoff = len(image)
    for header in headers:
        image.extend(struct.pack(">IIIIIIIIII", *header))

    ident = b"\x7fELF" + bytes([1, 2, 1]) + bytes(9)
    image[0:16] = ident
    struct.pack_into(">HHIIIIIHHHHHH", image, 16,
                     2, 20, 1, 0, 0, shoff, 0, 52, 0, 0, 40,
                     len(headers), len(headers) - 1)
    return bytes(image)


def simple_elf():
    text = struct.pack(">II", 0x3C000000, 0x48000001)
    data = struct.pack(">I", 0)
    strtab = b"\0_prolog\0"
    symbols = [
        (0, 0, 0, 0, 0, 0),
        (0, 0, 0, 0, 0, 1),           # section symbol .text
        (0, 0x20, 0, 0, 0, 2),        # section symbol .data
        (1, 4, 0, 0x12, 0, 1),        # _prolog, in .text at 4
    ]
    symtab = b"".join(struct.pack(">IIIBBH", *symbol) for symbol in symbols)
    rela = struct.pack(">IIi", 2, (2 << 8) | R_PPC_ADDR16_HA, 0)
    rela += struct.pack(">IIi", 4, (3 << 8) | R_PPC_REL24, 0)

    sections = [
        {"name": ".text", "type": SHT_PROGBITS,
         "flags": SHF_ALLOC | SHF_EXECINSTR, "addr": 0, "data": text},
        {"name": ".data", "type": SHT_PROGBITS,
         "flags": SHF_ALLOC | SHF_WRITE, "addr": 0x20, "data": data},
        {"name": ".bss", "type": SHT_NOBITS,
         "flags": SHF_ALLOC | SHF_WRITE, "addr": 0x40, "data": b"\0" * 0x10},
        {"name": ".symtab", "type": SHT_SYMTAB, "flags": 0, "addr": 0,
         "data": symtab, "link": 5, "info": 1, "entsize": 16},
        {"name": ".strtab", "type": 3, "flags": 0, "addr": 0, "data": strtab},
        {"name": ".rela.text", "type": SHT_RELA, "flags": 0, "addr": 0,
         "data": rela, "link": 4, "info": 1, "entsize": 12},
    ]
    return build_elf(sections)


class RelbuildTests(unittest.TestCase):
    def test_header_sections_and_entry_point(self):
        elf = relbuild.Elf(simple_elf())
        image, included, relocations = relbuild.build_rel(elf, "test.plf", 7)

        header = struct.unpack_from(">IIIIIIIIIIIIBBBBIIIIII", image, 0)
        self.assertEqual(header[0], 7)                 # id
        self.assertEqual(header[3], 3)                 # dummy, .text, .data
        self.assertEqual(header[8], 0x10)              # bss size
        self.assertEqual(header[12], 1)                # prolog section
        self.assertEqual(header[16], 4)                # prolog offset
        self.assertEqual(header[19], 5)                # align exponent
        self.assertEqual(header[20], 5)                # bss align exponent

        table = header[4]
        self.assertEqual(struct.unpack_from(">II", image, table), (0, 0))
        text_offset, text_size = struct.unpack_from(">II", image, table + 8)
        self.assertEqual(text_offset & ~1, 0x80)
        self.assertEqual(text_offset & 1, 1)           # executable flag
        self.assertEqual(text_size, 8)
        data_offset, data_size = struct.unpack_from(">II", image, table + 16)
        self.assertEqual(data_offset, 0xA0)
        self.assertEqual(data_size, 4)
        self.assertEqual([section.name for section in included],
                         [".text", ".data"])
        self.assertEqual(sum(len(entries) for entries in relocations.values()), 2)

    def test_relocation_list_is_delta_coded(self):
        elf = relbuild.Elf(simple_elf())
        image, _, _ = relbuild.build_rel(elf, "test.plf", 7)
        header = struct.unpack_from(">IIIIIIIIIIIIBBBBIIIIII", image, 0)

        entries = []
        offset = header[9]
        while True:
            entry = struct.unpack_from(">HBBI", image, offset)
            entries.append(entry)
            offset += 8
            if entry[1] == relbuild.REL_TYPE_STOP:
                break

        self.assertEqual(entries[0], (0, relbuild.REL_TYPE_SECT, 1, 0))
        self.assertEqual(entries[1], (2, R_PPC_ADDR16_HA, 2, 0))
        self.assertEqual(entries[2], (2, R_PPC_REL24, 1, 4))
        self.assertEqual(entries[3][1], relbuild.REL_TYPE_STOP)
        self.assertEqual(header[10], header[9] + 4 * 8)

    def test_import_table_names_the_module(self):
        elf = relbuild.Elf(simple_elf())
        image, _, _ = relbuild.build_rel(elf, "test.plf", 7)
        header = struct.unpack_from(">IIIIIIIIIIIIBBBBIIIIII", image, 0)
        self.assertEqual(struct.unpack_from(">II", image, header[10]), (7, header[9]))
        self.assertEqual(header[11], 8)

    def test_section_offsets_keep_link_distances(self):
        elf = relbuild.Elf(simple_elf())
        image, _, _ = relbuild.build_rel(elf, "test.plf", 7)
        header = struct.unpack_from(">IIIIIIIIIIIIBBBBIIIIII", image, 0)
        table = header[4]
        text = struct.unpack_from(">II", image, table + 8)[0] & ~1
        data = struct.unpack_from(">II", image, table + 16)[0] & ~1
        self.assertEqual(data - text, 0x20)

    def test_long_delta_uses_a_nop_record(self):
        entries = {
            1: [relbuild.Relocation(0, R_PPC_ADDR16_HA, 2, 0),
                relbuild.Relocation(0x10000, R_PPC_ADDR16_HA, 2, 0)],
        }
        encoded = relbuild.encode_relocation_list(entries)
        records = [struct.unpack_from(">HBBI", encoded, offset)
                   for offset in range(0, len(encoded), 8)]
        self.assertEqual(records[1][0], 0)
        self.assertEqual(records[2], (0xFFFF, relbuild.REL_TYPE_NOP, 0, 0))
        self.assertEqual(records[3][0], 1)
        self.assertEqual(records[-1][1], relbuild.REL_TYPE_STOP)

    def test_undefined_symbol_is_rejected(self):
        elf = relbuild.Elf(simple_elf())
        # Point the first relocation at the undefined null symbol.
        rela_offset = elf.sections[6].sh_offset
        image = bytearray(elf.image)
        struct.pack_into(">I", image, rela_offset + 4, (0 << 8) | R_PPC_ADDR16_HA)
        with self.assertRaises(relbuild.FormatError):
            relbuild.build_rel(relbuild.Elf(bytes(image)), "test.plf", 7)


if __name__ == "__main__":
    unittest.main()
