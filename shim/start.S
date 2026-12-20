/*
 * sweet boot shim entry: arm64 Linux Image header so Qualcomm ABL treats
 * us like a kernel. ABL enters at EL1, MMU/D-cache off, x0 = DTB pointer.
 */
	.section .text.head, "ax"
	.globl _head
_head:
	b	_start			/* code0 */
	.long	0			/* code1 */
	.quad	0			/* text_offset */
	.quad	_end			/* image_size (linked at 0) */
	.quad	0xa			/* flags: LE, 4K pages, place anywhere */
	.quad	0			/* res2 */
	.quad	0			/* res3 */
	.quad	0			/* res4 */
	.ascii	"ARM\x64"		/* magic */
	.long	0			/* res5 (PE offset) */

	.text
	.globl _start
_start:
	msr	daifset, #0xf
	mov	x19, x0			/* DTB pointer from ABL */
	msr	spsel, #1
	adr	x1, _stack_top
	mov	sp, x1
	adr	x1, vectors
	msr	vbar_el1, x1
	/* ABL has been seen to leave the boot core at EL2: keep a vector table
	 * there too, so an EL2 trap reports itself instead of hanging silently. */
	mrs	x1, CurrentEL
	cmp	x1, #0x8
	b.ne	7f
	adr	x1, vectors
	msr	vbar_el2, x1
7:	isb
	/* zero .bss */
	adr	x1, _bss_start
	adr	x2, _bss_end
1:	cmp	x1, x2
	b.hs	2f
	str	xzr, [x1], #8
	b	1b
2:	mov	x0, x19
	bl	shim_main
3:	wfe
	b	3b

/*
 * ABL has been observed to leave the primary core at EL2 on Qualcomm
 * devices. XNU's bootstrap code expects EL1 and immediately touches the
 * architected physical timer (CNTP_CTL_EL0); without this transition that
 * access traps as an undefined instruction.  Secondary CPU entry in XNU
 * already performs the same EL2 -> EL1 hand-off.
 *
 * x0 = physical boot_args, x1 = physical XNU entry.  The EL1 path is a
 * direct branch, so this remains compatible with firmware that already
 * entered the shim at EL1.
 */
	.globl xnu_enter
	.type xnu_enter, %function
xnu_enter:
	mrs	x2, CurrentEL
	cmp	x2, #0x8
	b.ne	1f
	/* Keep a valid EL1h stack until XNU installs its own bootstrap stack. */
	mov	x2, sp
	msr	sp_el1, x2
	/* EL1 is AArch64, with interrupts masked; no EL2 stage-2/traps. */
	mov	x2, #(1 << 31)
	msr	hcr_el2, x2
	msr	vttbr_el2, xzr
	msr	cptr_el2, xzr
	msr	mdcr_el2, xzr
	mov	x2, #3
	msr	cnthctl_el2, x2
	msr	cntvoff_el2, xzr
	/* Permit ICC system-register access after the exception-level change. */
	mrs	x2, icc_sre_el2
	orr	x2, x2, #1
	orr	x2, x2, #8
	msr	icc_sre_el2, x2
	/* Armv8 RES1 bits, MMU/cache disabled; XNU owns the final setup. */
	mov	x2, #0x0800
	movk	x2, #0x30d0, lsl #16
	msr	sctlr_el1, x2
	msr	elr_el2, x1
	mov	x2, #0x3c5
	msr	spsr_el2, x2
	/* Report the inherited state on the shim console. */
	mov	x19, x0
	mov	x20, x1
	adr	x0, s_hcr2
	mrs	x1, hcr_el2
	bl	con_hex
	adr	x0, s_cnth2
	mrs	x1, cnthctl_el2
	bl	con_hex
	adr	x0, s_spsr2
	mrs	x1, spsr_el2
	bl	con_hex
	mov	x0, x19
	mov	x1, x20
	dsb	sy
	isb
	eret
1:
	br	x1

/* PSCI CPU_ON target. x0 = context id = cpu index (1..7). */
	.globl secondary_entry
secondary_entry:
	msr	daifset, #0xf
	msr	spsel, #1
	adr	x1, _sec_stacks
	add	x1, x1, x0, lsl #12
	add	x1, x1, #0x1000
	mov	sp, x1
	adr	x1, vectors
	msr	vbar_el1, x1
	isb
	bl	secondary_main
4:	wfe
	b	4b

/*
 * Exception vectors. Each slot stashes x29/x30, loads its slot number
 * and jumps to the common path, which saves x0-x28 and calls
 * exc_handler(slot, regs). IRQs return; everything else ends in the
 * on-screen panic.
 */
.macro vent slot
	.balign	0x80
	stp	x29, x30, [sp, #-16]!
	mov	x29, #\slot
	b	exc_common
.endm

	.balign	0x800
	.globl vectors
vectors:
	vent 0
	vent 1
	vent 2
	vent 3
	vent 4
	vent 5
	vent 6
	vent 7
	vent 8
	vent 9
	vent 10
	vent 11
	vent 12
	vent 13
	vent 14
	vent 15

exc_common:
	sub	sp, sp, #(30 * 8)
	stp	x0, x1, [sp, #0]
	stp	x2, x3, [sp, #16]
	stp	x4, x5, [sp, #32]
	stp	x6, x7, [sp, #48]
	stp	x8, x9, [sp, #64]
	stp	x10, x11, [sp, #80]
	stp	x12, x13, [sp, #96]
	stp	x14, x15, [sp, #112]
	stp	x16, x17, [sp, #128]
	stp	x18, x19, [sp, #144]
	stp	x20, x21, [sp, #160]
	stp	x22, x23, [sp, #176]
	stp	x24, x25, [sp, #192]
	stp	x26, x27, [sp, #208]
	str	x28, [sp, #224]
	mov	x0, x29
	mov	x1, sp
	bl	exc_handler
	ldp	x0, x1, [sp, #0]
	ldp	x2, x3, [sp, #16]
	ldp	x4, x5, [sp, #32]
	ldp	x6, x7, [sp, #48]
	ldp	x8, x9, [sp, #64]
	ldp	x10, x11, [sp, #80]
	ldp	x12, x13, [sp, #96]
	ldp	x14, x15, [sp, #112]
	ldp	x16, x17, [sp, #128]
	ldp	x18, x19, [sp, #144]
	ldp	x20, x21, [sp, #160]
	ldp	x22, x23, [sp, #176]
	ldp	x24, x25, [sp, #192]
	ldp	x26, x27, [sp, #208]
	ldr	x28, [sp, #224]
	add	sp, sp, #(30 * 8)
	ldp	x29, x30, [sp], #16
	eret

	.section .rodata
	.balign	8
s_hcr2:		.asciz	"HCR2"
s_cnth2:	.asciz	"CNTH2"
s_spsr2:	.asciz	"SPSR2"
