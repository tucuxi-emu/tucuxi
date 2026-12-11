# Phase 3 IRQ guest test.
#
# Installs an external-interrupt handler at 0x80000500, enables MSR[EE],
# opens /dev/es through IPC, and waits for the handler to report success.
# The handler clears the PPC IRQ flag and writes 1 to 0x80001008.
#
# Result words: fd, open result, irq success.

	.section .text
	.globl _start
_start:
	lis	1, 0x8000
	addi	1, 1, 0x7FF0

	# external IRQ vector 0x80000500 -> handler 0x80000580
	lis	4, 0x8000
	lis	5, 0x4800
	ori	5, 5, 0x0080
	stw	5, 0x500(4)

	# handler at 0x80000580
	lis	6, 0x38A0
	ori	6, 6, 0x0001
	stw	6, 0x580(4)		# li r5, 1
	lis	6, 0x3CC0
	ori	6, 6, 0x8000
	stw	6, 0x584(4)		# lis r6, 0x8000
	lis	6, 0x38C6
	ori	6, 6, 0x1000
	stw	6, 0x588(4)		# addi r6, r6, 0x1000
	lis	6, 0x90A6
	ori	6, 6, 0x0008
	stw	6, 0x58C(4)		# stw r5, 8(r6)
	lis	6, 0x3CE0
	ori	6, 6, 0xCC00
	stw	6, 0x590(4)		# lis r7, 0xCC00
	lis	6, 0x38A0
	ori	6, 6, 0x4000
	stw	6, 0x594(4)		# li r5, 0x4000
	lis	6, 0x90A7
	ori	6, 6, 0x3000
	stw	6, 0x598(4)		# stw r5, 0x3000(r7)
	lis	6, 0x4C00
	ori	6, 6, 0x0064
	stw	6, 0x59C(4)		# rfi

	# enable MSR[EE]
	mfmsr	3
	ori	3, 3, 0x8000
	mtmsr	3

	# unmask PPC IRQ bit 14 (IPC/ACR)
	lis	7, 0xCC00
	li	5, 0x4000
	stw	5, 0x3004(7)

	# ---- open("/dev/es") ----
	lis	4, 0x9000
	li	5, 1
	stw	5, 0x1000(4)
	li	5, 0
	stw	5, 0x1004(4)
	stw	5, 0x1008(4)
	lis	5, 0x1000
	ori	5, 5, 0x2000
	stw	5, 0x100C(4)
	li	5, 0
	stw	5, 0x1010(4)

	lis	6, 0x2F64
	ori	6, 6, 0x6576
	stw	6, 0x2000(4)
	lis	6, 0x2F65
	ori	6, 6, 0x7300
	stw	6, 0x2004(4)

	lis	7, 0xCD00
	lis	5, 0x1000
	ori	5, 5, 0x1000
	stw	5, 0(7)
	li	5, 1
	stw	5, 4(7)

	# wait for the handler to clear the request
	lis	8, 0x8000
	addi	8, 8, 0x1000
1:	lwz	5, 8(8)
	cmpwi	5, 0
	beq	1b

	lwz	5, 0x1008(4)		# fd
	stw	5, 0(8)
	lwz	5, 0x1004(4)		# open result
	stw	5, 4(8)

	lwz	3, 0(8)
	sc
2:	b	2b
