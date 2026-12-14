#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Pack a linked PowerPC ELF into a Nintendo REL module.

The module is linked at address 0 with --emit-relocs, so the ELF keeps a
relocation record for every absolute address and every cross-section branch.
This tool lays the allocated sections into a REL file, preserving their
relative distances (the loader copies the whole file to one base address), and
converts the ELF relocations into the REL imp/relocation lists.

REL layout, from the WiiBrew and Custom Mario Kart Wiiki format pages:

    0x4C header, section table (entry 0 is a dummy), .plf name, section data,
    then one relocation list per imported module and the imp table.

Relocations address the module itself through an imp entry whose module id is
the header's id, and main.dol through module id 0. Only self relocations are
generated here; an undefined symbol is an error, not an external import.

Usage:
    relbuild.py module.elf module.rel [--name rel_probe.plf] [--id 1]
                [--c-source source/module_rel.c] [--c-symbol module_rel]
"""

import argparse
import struct
import sys

SHT_PROGBITS = 1
SHT_SYMTAB = 2
SHT_RELA = 4
SHT_NOBITS = 8
SHT_REL = 9
SHF_ALLOC = 0x2
SHF_EXECINSTR = 0x4
SHN_UNDEF = 0
SHN_ABS = 0xFFF1

REL_HEADER_SIZE = 0x4C
REL_TYPE_NOP = 201
REL_TYPE_SECT = 202
REL_TYPE_STOP = 203

# REL relocation types, identical to the PowerPC ELF ones this tool reads.
R_PPC_ADDR32 = 1
R_PPC_ADDR24 = 2
R_PPC_ADDR16 = 3
R_PPC_ADDR16_LO = 4
R_PPC_ADDR16_HI = 5
R_PPC_ADDR16_HA = 6
R_PPC_ADDR14 = 7
R_PPC_REL24 = 10
R_PPC_REL14 = 11

SUPPORTED_TYPES = {
    R_PPC_ADDR32,
    R_PPC_ADDR24,
    R_PPC_ADDR16,
    R_PPC_ADDR16_LO,
    R_PPC_ADDR16_HI,
    R_PPC_ADDR16_HA,
    R_PPC_ADDR14,
    R_PPC_REL24,
    R_PPC_REL14,
}


class FormatError(Exception):
    """The input ELF cannot be packed."""


def align_up(value, alignment):
    return (value + alignment - 1) & ~(alignment - 1)


class Section:
    def __init__(self, index, name, fields, data):
        (self.sh_name, self.sh_type, self.sh_flags, self.sh_addr, self.sh_offset,
         self.sh_size, self.sh_link, self.sh_info, self.sh_addralign,
         self.sh_entsize) = fields
        self.index = index
        self.name = name
        self.data = data
        self.rel_index = None


class Symbol:
    def __init__(self, fields):
        (self.st_name, self.st_value, self.st_size, self.st_info, self.st_other,
         self.st_shndx) = fields


class Elf:
    def __init__(self, image):
        if image[:4] != b"\x7fELF":
            raise FormatError("not an ELF file")
        if image[4] != 1:
            raise FormatError("not a 32-bit ELF")
        if image[5] != 2:
            raise FormatError("not a big-endian ELF")
        self.image = image
        (self.e_shoff,) = struct.unpack_from(">I", image, 0x20)
        (self.e_shentsize,) = struct.unpack_from(">H", image, 0x2E)
        (self.e_shnum,) = struct.unpack_from(">H", image, 0x30)
        (self.e_shstrndx,) = struct.unpack_from(">H", image, 0x32)
        if self.e_shentsize != 40:
            raise FormatError("unexpected section header size")
        raw = []
        for i in range(self.e_shnum):
            offset = self.e_shoff + i * self.e_shentsize
            raw.append(struct.unpack_from(">IIIIIIIIII", image, offset))
        names_section = raw[self.e_shstrndx]
        names = self.section_data(names_section)
        self.sections = []
        for i, fields in enumerate(raw):
            name = self.string(names, fields[0])
            if fields[1] == SHT_NOBITS or fields[4] == 0:
                data = b""
            else:
                data = self.section_data(fields)
            self.sections.append(Section(i, name, fields, data))

    def section_data(self, fields):
        offset, size = fields[4], fields[5]
        if offset + size > len(self.image):
            raise FormatError("section extends past the end of the file")
        return self.image[offset:offset + size]

    @staticmethod
    def string(table, offset):
        end = table.find(b"\0", offset)
        if offset >= len(table) or end < 0:
            raise FormatError("bad string table offset")
        return table[offset:end].decode("latin-1")

    def symbol_table(self, section):
        symbols = []
        for offset in range(0, len(section.data), section.sh_entsize):
            fields = struct.unpack_from(">IIIBBH", section.data, offset)
            symbols.append(Symbol(fields))
        return symbols


def collect_sections(elf):
    """Allocated, initialized sections in address order, and the bss size."""
    included = []
    bss_start = None
    bss_end = 0
    for section in elf.sections:
        if not (section.sh_flags & SHF_ALLOC):
            continue
        if section.sh_type == SHT_NOBITS:
            if section.sh_size:
                bss_start = (section.sh_addr if bss_start is None
                             else min(bss_start, section.sh_addr))
                bss_end = max(bss_end, section.sh_addr + section.sh_size)
            continue
        if section.sh_size == 0:
            continue
        if section.name.startswith(".eh_frame") or section.name.startswith(".note"):
            continue
        if section.sh_type != SHT_PROGBITS:
            continue
        included.append(section)
    included.sort(key=lambda section: section.sh_addr)
    if not included:
        raise FormatError("the ELF has no allocated sections")
    if included[0].sh_addr != 0:
        raise FormatError("the first section does not start at address 0; "
                          "link the module at 0")
    bss_size = 0 if bss_start is None else bss_end - bss_start
    return included, bss_size


def find_symbol(elf, name):
    for section in elf.sections:
        if section.sh_type != SHT_SYMTAB:
            continue
        names = elf.sections[section.sh_link].data
        for symbol in elf.symbol_table(section):
            if elf.string(names, symbol.st_name) == name:
                return symbol
    return None


def entry_point(elf, included, symbol_name):
    """(rel section index, offset) of a symbol, or (0, 0) when it is missing."""
    symbol = find_symbol(elf, symbol_name)
    if symbol is None or symbol.st_shndx == SHN_UNDEF:
        return 0, 0
    for section in included:
        if section.index == symbol.st_shndx:
            return section.rel_index, symbol.st_value - section.sh_addr
    raise FormatError(f"{symbol_name} is not in an allocated section")


class Relocation:
    def __init__(self, offset, kind, target_section, addend):
        self.offset = offset
        self.kind = kind
        self.target_section = target_section
        self.addend = addend


def collect_relocations(elf, included):
    by_index = {section.index: section for section in included}
    patch_sections = {}

    for section in elf.sections:
        if section.sh_type not in (SHT_REL, SHT_RELA):
            continue
        patch = by_index.get(section.sh_info)
        if patch is None:
            continue
        symtab = elf.sections[section.sh_link]
        if symtab.sh_type != SHT_SYMTAB:
            raise FormatError(f"{section.name} does not link to a symbol table")
        symbols = elf.symbol_table(symtab)
        string_table = elf.sections[symtab.sh_link].data
        rela = section.sh_type == SHT_RELA
        entry_size = 12 if rela else 8
        for offset in range(0, section.sh_size, entry_size):
            if rela:
                r_offset, r_info, r_addend = struct.unpack_from(">IIi", section.data, offset)
            else:
                r_offset, r_info = struct.unpack_from(">II", section.data, offset)
                r_addend = 0
            kind = r_info & 0xFF
            if kind == 0:
                continue
            if kind not in SUPPORTED_TYPES:
                raise FormatError(f"unsupported relocation type {kind} in {section.name}")
            symbol = symbols[r_info >> 8]
            name = elf.string(string_table, symbol.st_name) or "section symbol"
            if symbol.st_shndx == SHN_UNDEF:
                raise FormatError(f"{section.name}: undefined symbol {name}")
            target = by_index.get(symbol.st_shndx)
            if target is None:
                raise FormatError(f"{section.name}: {name} is not in an allocated section")
            addend = symbol.st_value - target.sh_addr + r_addend
            if not 0 <= addend <= target.sh_size:
                raise FormatError(f"{section.name}: {name} addend is outside its section")
            patch_sections.setdefault(patch.rel_index, []).append(
                Relocation(r_offset - patch.sh_addr, kind, target.rel_index, addend))

    for relocations in patch_sections.values():
        relocations.sort(key=lambda relocation: relocation.offset)
    return patch_sections


def encode_relocation_list(relocations):
    """One imp entry's list: section switches and delta-coded relocations."""
    out = bytearray()

    def entry(offset, kind, section, addend):
        out.extend(struct.pack(">HBBI", offset, kind, section, addend))

    for patch_section in sorted(relocations):
        entry(0, REL_TYPE_SECT, patch_section, 0)
        previous = 0
        for relocation in relocations[patch_section]:
            delta = relocation.offset - previous
            previous = relocation.offset
            while delta > 0xFFFF:
                entry(0xFFFF, REL_TYPE_NOP, 0, 0)
                delta -= 0xFFFF
            entry(delta, relocation.kind, relocation.target_section, relocation.addend)
    entry(0, REL_TYPE_STOP, 0, 0)
    return bytes(out)


def build_rel(elf, name, module_id):
    included, bss_size = collect_sections(elf)
    for index, section in enumerate(included, start=1):
        section.rel_index = index

    num_sections = len(included) + 1
    name_bytes = name.encode("ascii") + b"\0"
    section_info_offset = REL_HEADER_SIZE
    name_offset = section_info_offset + num_sections * 8
    data_base = align_up(name_offset + len(name_bytes), 32)

    # Every section keeps its link-time address as a fixed offset from one
    # base, so PC-relative branches survive the move without relocation.
    layout = []
    for section in included:
        file_offset = data_base + section.sh_addr
        layout.append((section, file_offset))
    end = max(file_offset + section.sh_size for section, file_offset in layout)

    patch_sections = collect_relocations(elf, included)
    image = bytearray(end)
    for section, file_offset in layout:
        image[file_offset:file_offset + section.sh_size] = section.data

    image.extend(b"\0" * (align_up(len(image), 4) - len(image)))
    rel_offset = len(image)
    if patch_sections:
        encoded = encode_relocation_list(patch_sections)
        image.extend(encoded)
    else:
        # A list with only the stop entry keeps the imp table well formed.
        image.extend(struct.pack(">HBBI", 0, REL_TYPE_STOP, 0, 0))
    image.extend(b"\0" * (align_up(len(image), 4) - len(image)))

    imp_offset = len(image)
    image.extend(struct.pack(">II", module_id, rel_offset))
    imp_size = 8

    prolog_section, prolog = entry_point(elf, included, "_prolog")
    epilog_section, epilog = entry_point(elf, included, "_epilog")
    unresolved_section, unresolved = entry_point(elf, included, "_unresolved")

    header = struct.pack(
        ">IIIIIIIIIIIIBBBBIIIIII",
        module_id, 0, 0, num_sections, section_info_offset, name_offset,
        len(name_bytes), 3, bss_size, rel_offset, imp_offset, imp_size,
        prolog_section, epilog_section, unresolved_section, 0,
        prolog, epilog, unresolved, 5, 5, 0)

    table = bytearray()
    table.extend(struct.pack(">II", 0, 0))
    for section, file_offset in layout:
        offset = file_offset | (1 if section.sh_flags & SHF_EXECINSTR else 0)
        table.extend(struct.pack(">II", offset, section.sh_size))

    image[0:REL_HEADER_SIZE] = header
    image[section_info_offset:section_info_offset + len(table)] = table
    image[name_offset:name_offset + len(name_bytes)] = name_bytes
    return bytes(image), included, patch_sections


def c_source(image, symbol):
    lines = [
        "/* Generated by tools/relbuild.py; do not edit. */",
        "#include <stddef.h>",
        "",
        f"const unsigned char {symbol}[] __attribute__((aligned(32))) = {{",
    ]
    for start in range(0, len(image), 12):
        chunk = image[start:start + 12]
        lines.append("   " + ", ".join(f"0x{byte:02X}" for byte in chunk) + ",")
    lines.append("};")
    lines.append(f"const size_t {symbol}_size = {len(image)};")
    lines.append("")
    return "\n".join(lines)


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("elf", help="linked module ELF, built with --emit-relocs")
    parser.add_argument("output", help="REL file to write")
    parser.add_argument("--name", default="module.plf",
                        help="module name stored in the REL (default: module.plf)")
    parser.add_argument("--id", type=lambda value: int(value, 0), default=1,
                        help="module id (default: 1)")
    parser.add_argument("--c-source", help="also write a C array for the probe")
    parser.add_argument("--c-symbol", default="module_rel",
                        help="C symbol for --c-source (default: module_rel)")
    args = parser.parse_args(argv)

    with open(args.elf, "rb") as handle:
        elf = Elf(handle.read())
    try:
        image, included, relocations = build_rel(elf, args.name, args.id)
    except FormatError as error:
        print(f"relbuild: {error}", file=sys.stderr)
        return 1

    with open(args.output, "wb") as handle:
        handle.write(image)
    if args.c_source:
        with open(args.c_source, "w", encoding="ascii") as handle:
            handle.write(c_source(image, args.c_symbol))

    total = sum(len(entries) for entries in relocations.values())
    print(f"relbuild: {args.output}: {len(image)} bytes, "
          f"{len(included)} sections, {total} relocations")
    for section in included:
        print(f"  section {section.rel_index}: {section.name} "
              f"{section.sh_size} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
