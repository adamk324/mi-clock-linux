// SPDX-License-Identifier: GPL-2.0
/*
 * Early console on the framebuffer that the Xiaomi Mi Smart Clock's bootloader
 * leaves running. The clock has no reachable serial port, so without this a
 * crash before the framebuffer driver starts would be invisible.
 *
 * Two facts measured on the clock:
 *  - the display blends by alpha, so every pixel needs alpha 0xff;
 *  - the panel is mounted sideways. Text is drawn turned, like fbcon=rotate:3.
 *
 * Use "earlycon=clockfb keep_bootcon". It goes quiet by itself as soon as the
 * normal framebuffer console owns the screen.
 */
#include <linux/console.h>
#include <linux/tty_port.h>
#include <linux/console_struct.h>
#include <linux/font.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/serial_core.h>

#include <asm/early_ioremap.h>

#define FB_PHYS		0x7f2c0000UL
#define FB_COLS		480		/* as scanned out */
#define FB_ROWS		800
#define FB_PITCH	(FB_COLS * 4)
#define FB_SIZE		(FB_PITCH * FB_ROWS)

#define GLYPH_W		8
#define GLYPH_H		16
#define TEXT_COLS	(FB_ROWS / GLYPH_W)
#define TEXT_LINES	(FB_COLS / GLYPH_H)

#define INK		0xffffffffU
#define PAPER		0xff000000U

static const struct font_desc *clockfb_font;
static void __iomem *clockfb_mem;	/* whole framebuffer, once ioremap works */
static unsigned int clockfb_x, clockfb_line;

static __ref void clockfb_glyph(unsigned int col, unsigned int line, unsigned char c)
{
	const unsigned char *bits = font_data_buf(clockfb_font->data) + c * GLYPH_H;
	/* Text column 0 is at the bottom of the scanned-out picture. */
	unsigned long off = (FB_ROWS - (col + 1) * GLYPH_W) * FB_PITCH;
	void __iomem *fb;
	unsigned int x, y;

	if (clockfb_mem)
		fb = clockfb_mem + off;
	else
		fb = early_ioremap(FB_PHYS + off, GLYPH_W * FB_PITCH);
	if (!fb)
		return;

	for (x = 0; x < GLYPH_W; x++) {
		void __iomem *p = fb + (GLYPH_W - 1 - x) * FB_PITCH +
				  line * GLYPH_H * 4;

		for (y = 0; y < GLYPH_H; y++)
			writel_relaxed(bits[y] & (0x80 >> x) ? INK : PAPER, p + y * 4);
	}

	if (!clockfb_mem)
		early_iounmap(fb, GLYPH_W * FB_PITCH);
}

static void clockfb_clear_line(unsigned int line)
{
	unsigned int col;

	for (col = 0; col < TEXT_COLS; col++)
		clockfb_glyph(col, line, ' ');
}

/*
 * Moving the picture up would mean slow reads of the framebuffer, so the text
 * starts again at the top. The empty line marks where the newest text ends.
 */
static void clockfb_newline(void)
{
	clockfb_x = 0;
	clockfb_line = (clockfb_line + 1) % TEXT_LINES;
	clockfb_clear_line(clockfb_line);
	clockfb_clear_line((clockfb_line + 1) % TEXT_LINES);
}

static bool clockfb_replaced(void)
{
	struct vc_data *vc = vc_cons[0].d;

	return vc && vc->vc_sw && vc->vc_sw != &dummy_con;
}

static void clockfb_write(struct console *con, const char *s, unsigned int n)
{
	if (clockfb_replaced())
		return;

	while (n--) {
		unsigned char c = *s++;

		if (c == '\n') {
			clockfb_newline();
			continue;
		}
		if (c == '\r')
			continue;
		if (clockfb_x == TEXT_COLS)
			clockfb_newline();
		clockfb_glyph(clockfb_x++, clockfb_line, c);
	}
}

static int __init clockfb_remap(void)
{
	if (clockfb_font)
		clockfb_mem = ioremap_wc(FB_PHYS, FB_SIZE);
	return 0;
}
early_initcall(clockfb_remap);

static int __init clockfb_setup(struct earlycon_device *device, const char *opt)
{
	unsigned int line;

	clockfb_font = &font_vga_8x16;
	for (line = 0; line < TEXT_LINES; line++)
		clockfb_clear_line(line);
	device->con->write = clockfb_write;
	return 0;
}
EARLYCON_DECLARE(clockfb, clockfb_setup);
