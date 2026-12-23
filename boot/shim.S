// SPDX-License-Identifier: GPL-2.0
// Runs between the clock's bootloader (LK) and Linux.
//
// LK unpacks our gzip'd blob to 0x40080000 and jumps to its first byte, at EL2
// with the MMU off. We stop the watchdog, so that a hang leaves its message on
// the screen, write LK's cached data back, erase the text LK shows on top of
// our picture, paint the panel green, and enter Linux with x0 = device tree.
//
// Position-independent. tools/mkboot.py fills in the three addresses at the end.
// -DQEMU leaves out the clock's own registers, which QEMU does not have.

#define BLOB	0x40080000
#define FB	0x7f2c0000
#define FB_SIZE	0x700000		// all of LK's framebuffer memory
#define FB_PX	(480 * 800)		// a8r8g8b8; the panel blends by alpha
#define OVL	0x14007000		// display overlay engine
#define WDT	0x10007000
#define WDT_OFF	0x22000000		// key 0x22, enable bit clear

	.text
	.global _start
_start:
	msr	daifset, #0xf
#ifndef QEMU
	ldr	x0, =WDT
	ldr	w1, =WDT_OFF
	str	w1, [x0]
	dsb	sy
#endif
	ldr	x20, dtb
	ldr	x21, entry
	ldr	x1, end
	ldr	x0, =BLOB
	bl	flush
	ldr	x0, =FB
	add	x1, x0, #FB_SIZE
	bl	flush
	ic	iallu
	dsb	sy
	isb

	ldr	x0, =FB
	ldr	w1, =FB_PX
	ldr	w3, =0xff00ff00
1:	str	w3, [x0], #4
	subs	w1, w1, #1
	b.ne	1b
	dsb	sy

#ifndef QEMU
	// LK draws its messages in pictures of their own, placed after the panel's
	// in its framebuffer memory. Zero them: alpha 0 is transparent. Turning a
	// layer off instead garbled the panel. Registers need 32-bit accesses.
	ldr	x0, =OVL
	ldr	w1, [x0, #0x2c]			// OVL_SRC_CON: bit n = layer n on
	ldr	x8, =(FB + FB_PX * 4)
	ldr	x9, =(FB + FB_SIZE)
	mov	x3, #0
2:	lsr	w4, w1, w3
	tbz	w4, #0, 4f
	add	x5, x0, x3, lsl #5
	ldr	w6, [x5, #0xf40]		// layer address
	ldr	w10, [x5, #0x38]		// height << 16 | width
	lsr	w10, w10, #16
	ldr	w11, [x5, #0x44]		// bytes per row
	and	w11, w11, #0xffff
	umaddl	x10, w10, w11, x6
	cmp	x6, x8
	b.lo	4f				// the panel's own picture
	cmp	x10, x9
	b.hi	4f				// not all in LK's memory
	orr	x11, x6, x10
	tst	x11, #3
	b.ne	4f
3:	cmp	x6, x10
	b.hs	4f
	str	wzr, [x6], #4
	b	3b
4:	add	x3, x3, #1
	cmp	x3, #4
	b.lo	2b
	dsb	sy
#endif
	mov	x0, x20
	mov	x1, xzr
	mov	x2, xzr
	mov	x3, xzr
	br	x21

flush:	dc	civac, x0			// [x0, x1), 64-byte lines
	add	x0, x0, #64
	cmp	x0, x1
	b.lo	flush
	dsb	sy
	ret

	.ltorg
	.align 3
dtb:	.quad	0
entry:	.quad	0
end:	.quad	0
