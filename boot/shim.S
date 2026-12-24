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
#define OVL_ADDR 0x14007f40		// display overlay engine: address of layer 0, 1, 2 ...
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
	// LK leaves three full-screen layers on: its picture, and two on top with
	// its messages. Where it puts them depends on how the clock was started: on
	// a normal start the first is at 0x7f1c0000, otherwise at FB. So move them:
	// the first to our picture, the others to cleared memory after it (alpha 0
	// is transparent). Turning them off instead garbled the panel. Registers
	// need 32-bit accesses.
	ldr	x8, =(FB + FB_PX * 4)
	ldr	x9, =(FB + FB_SIZE)
	mov	x0, x8
2:	stp	xzr, xzr, [x0], #16
	cmp	x0, x9
	b.lo	2b
	dsb	sy
	ldr	x0, =OVL_ADDR
	ldr	w1, =FB
	str	w1, [x0]
	str	w8, [x0, #0x20]
	str	w8, [x0, #0x40]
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
