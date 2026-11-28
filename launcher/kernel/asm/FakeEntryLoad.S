#include <asm.h>

.set	RESET_STATUS,	0xD3003420
.set	FLUSH_LEN,		0xD3003424
.set	FLUSH_ADDR,		0xD3003428
.set	COLD_FLUSH_LEN,	0xD300342C
.set	COLD_FLUSH_ADDR,	0xD3003430

FakeEntryLoad:
	lis		%r3,	RESET_STATUS@h
	li		%r0,	0x4DEA
	stw		%r0,	RESET_STATUS@l(%r3)
wait_loop:
	lwz		%r4,	RESET_STATUS@l(%r3)
	cmplw	%r4,	%r0
	beq		wait_loop
	mtlr	%r4

	lwz		%r4,	FLUSH_LEN@l(%r3)
	mtctr	%r4

	li		%r0,	0
	lwz		%r4,	FLUSH_ADDR@l(%r3)
InvalidateRange1:
	dcbi	%r0,	%r4
	icbi	%r0,	%r4
	addi	%r4,	%r4,	0x20
	bdnz	InvalidateRange1

	li		%r4,	0x100
	mtctr	%r4
	lis		%r4,	0x8000
	ori		%r4,	%r4,	0x1000

InvalidateRange2:
	dcbi	%r0,	%r4
	icbi	%r0,	%r4
	addi	%r4,	%r4,	0x20
	bdnz	InvalidateRange2

	# Matches susamune/mod_boot.h. The kernel clears this on every entry.
	lwz		%r4,	COLD_FLUSH_LEN@l(%r3)
	mr		%r5,	%r4
	clrlwi	%r4,	%r4,	4
	cmpwi	%r4,	0
	beq		InvalidateDone
	mtctr	%r4
	lwz		%r4,	COLD_FLUSH_ADDR@l(%r3)
InvalidateCold:
	dcbi	%r0,	%r4
	icbi	%r0,	%r4
	addi	%r4,	%r4,	0x20
	bdnz	InvalidateCold
	# r5 retains the published layout bits through both spans.
	cmpwi	%r5,	0
	bge		InvalidateDone
	andis.	%r6,	%r5,	0x2000
	beq		StandardMenuCode
	lis		%r4,	0x9349
	ori		%r4,	%r4,	0x8000
	li		%r6,	0x2c00
	b		MenuCodeCount
StandardMenuCode:
	andis.	%r6,	%r5,	0x4000
	beq		LegacyMenuCode
	lis		%r4,	0x9340
	li		%r6,	0x400
	b		MenuCodeCount
LegacyMenuCode:
	lis		%r4,	0x91CF
	ori		%r4,	%r4,	0x9000
	li		%r6,	0x208
MenuCodeCount:
	mtctr	%r6
InvalidateMenuCode:
	dcbi	%r0,	%r4
	icbi	%r0,	%r4
	addi	%r4,	%r4,	0x20
	bdnz	InvalidateMenuCode
	andis.	%r6,	%r5,	0x1000
	beq		InvalidateDone
	lis		%r4,	0x91CF
	ori		%r4,	%r4,	0x9000
	li		%r6,	0x208
	mtctr	%r6
InvalidateLowerMenuCode:
	dcbi	%r0,	%r4
	icbi	%r0,	%r4
	addi	%r4,	%r4,	0x20
	bdnz	InvalidateLowerMenuCode
InvalidateDone:
	sync
	isync

	blr
