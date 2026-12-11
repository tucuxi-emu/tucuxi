# Phase 3 IPC guest test.
#
# Opens /dev/es, calls ES GetTitleId through IOS_Ioctlv, stores the fd and the
# title id words at 0x80001000..0x80001008, then halts with sc.
#
# The IPC request pointers are physical (0x1000xxxx); the VM translates them to
# the MEM2 guest window.

	.section .text
	.globl _start
_start:
	lis	1, 0x8000
	addi	1, 1, 0x7FF0

	lis	4, 0x9000		# request/vector base in MEM2

	# ---- open("/dev/es") ----
	li	5, 1
	stw	5, 0x1000(4)		# cmd = open
	li	5, 0
	stw	5, 0x1004(4)		# result
	stw	5, 0x1008(4)		# fd
	lis	5, 0x1000
	ori	5, 5, 0x2000
	stw	5, 0x100C(4)		# path physical
	li	5, 0
	stw	5, 0x1010(4)		# mode = 0

	lis	6, 0x2F64		# "/dev"
	ori	6, 6, 0x6576
	stw	6, 0x2000(4)
	lis	6, 0x2F65		# "/es\0"
	ori	6, 6, 0x7300
	stw	6, 0x2004(4)

	lis	7, 0xCD00		# IPC registers
	lis	5, 0x1000
	ori	5, 5, 0x1000
	stw	5, 0(7)			# PPCMSG
	li	5, 1
	stw	5, 4(7)			# X1

1:	lwz	5, 4(7)
	andi.	5, 5, 4
	beq	1b

	lis	8, 0x8000		# result area
	addi	8, 8, 0x1000
	lwz	5, 0x1008(4)		# fd
	stw	5, 0(8)
	lwz	5, 0x1004(4)		# open result
	stw	5, 4(8)

	# ---- ioctlv(fd, 0x20, GetTitleId) ----
	li	5, 7
	stw	5, 0x1000(4)		# cmd = ioctlv
	li	5, 0
	stw	5, 0x1004(4)		# result
	li	5, 1
	stw	5, 0x1008(4)		# fd
	li	5, 0x20
	stw	5, 0x100C(4)		# ioctl
	li	5, 0
	stw	5, 0x1010(4)		# argcin
	li	5, 1
	stw	5, 0x1014(4)		# argcio
	lis	5, 0x1000
	ori	5, 5, 0x3000
	stw	5, 0x1018(4)		# argv physical

	lis	5, 0x1000
	ori	5, 5, 0x4000
	stw	5, 0x3000(4)		# out data physical
	li	5, 8
	stw	5, 0x3004(4)		# out length

	lis	5, 0x1000
	ori	5, 5, 0x1000
	stw	5, 0(7)			# PPCMSG
	li	5, 1
	stw	5, 4(7)			# X1

2:	lwz	5, 4(7)
	andi.	5, 5, 4
	beq	2b

	lwz	5, 0x4000(4)		# title id high
	stw	5, 8(8)
	lwz	5, 0x4004(4)		# title id low
	stw	5, 12(8)

	lwz	3, 0(8)			# report fd in r3
	sc
3:	b	3b
