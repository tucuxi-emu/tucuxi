/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Module layout for the REL probe. Sections sit at fixed addresses from 0 so
 * the packer can keep their relative distances when it writes the REL: the
 * loader copies the whole file to one base address, so every relative branch
 * stays valid and only absolute addresses need relocations.
 */

OUTPUT_FORMAT("elf32-powerpc")
ENTRY(_prolog)

SECTIONS
{
	. = 0;
	.text : { *(.text*) }
	. = ALIGN(32);
	.rodata : { *(.rodata*) }
	. = ALIGN(32);
	.data : { *(.data*) *(.sdata*) }
	. = ALIGN(32);
	.bss : { *(.bss*) *(COMMON) }
	/DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) }
}
