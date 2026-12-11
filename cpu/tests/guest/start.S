# Phase 1 guest smoke test.
#
# Assembles to a Wii PPC program that writes 42 to 0x80001000 and halts with sc.
# The host interpreter must end with r3 = 42 and that word set.

	.section .text
	.globl _start
_start:
	lis	1, 0x8000
	addi	1, 1, 0x7FF0		# stack top: 0x80007FF0

	li	3, 41
	addi	3, 3, 1			# r3 = 42

	lis	4, 0x8000
	stw	3, 0x1000(4)		# *(0x80001000) = 42

	sc				# halt in the Phase 1 interpreter

1:	b	1b
