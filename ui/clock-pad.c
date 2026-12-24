// SPDX-License-Identifier: GPL-2.0
/*
 * For the desktop: the touch screen as a touchpad, and a keyboard one can see through.
 *
 *   clock-pad [touch device]     until it is stopped
 *
 *   slide: move the pointer      tap: click          hold, then slide: drag
 *   hold and let go: right click
 *   two fingers: scroll          tap with two fingers: keyboard on or off
 *
 * The touch chip follows two fingers at most.
 *
 * The keyboard is also shown while /run/desktop/keyboard exists. It is not a
 * window: the display chip has several layers, and mixes them by itself. Layer 0
 * is the desktop, and the keyboard is drawn on layer 1. The paths of the two input
 * devices this makes are left in /run/desktop/devices.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define W 800
#define H 480
#define STATE "/run/desktop/"

/* Display chip: overlay engine registers, and picture memory (see boot/shim.S). */
#define OVL 0x14007000
#define LAYER_CON(n) (0x30 + 0x20 * (n))
#define LAYER_ADDR(n) (0xf40 + 0x20 * (n))
#define USE_ALPHA 0x100
#define KEYS_AT 0x7f437000
#define EMPTY_AT 0x7f849000

struct glyph { int code, off, w, h, dx, dy, adv; };
struct font { const struct glyph *g; int n; const unsigned char *data; int ascent, descent; };
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#include "font.h"

static volatile uint32_t *ovl, *layer;
static uint32_t old_con;
static int mouse, board, chip = -1;
static volatile sig_atomic_t stop;

static void on_signal(int s)
{
	(void)s;
	stop = 1;
}

static long ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* ---- input devices ---- */

static void emit(int fd, int type, int code, int value)
{
	struct input_event e = { .type = type, .code = code, .value = value };

	if (write(fd, &e, sizeof(e)) != sizeof(e))
		stop = 1;
}

static void sync_events(int fd)
{
	emit(fd, EV_SYN, SYN_REPORT, 0);
}

static void click(int button)
{
	emit(mouse, EV_KEY, button, 1);
	sync_events(mouse);
	emit(mouse, EV_KEY, button, 0);
	sync_events(mouse);
}

static int device(const char *name, int pointer, FILE *paths)
{
	struct uinput_setup s = { .id = { .bustype = BUS_VIRTUAL, .vendor = 1, .product = 1 + pointer } };
	char sys[64], cmd[160], line[64] = "";
	int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	FILE *f;

	if (fd < 0)
		return -1;
	ioctl(fd, UI_SET_EVBIT, EV_KEY);
	if (pointer) {
		ioctl(fd, UI_SET_EVBIT, EV_REL);
		ioctl(fd, UI_SET_RELBIT, REL_X);
		ioctl(fd, UI_SET_RELBIT, REL_Y);
		ioctl(fd, UI_SET_RELBIT, REL_WHEEL);
		ioctl(fd, UI_SET_RELBIT, REL_HWHEEL);
		ioctl(fd, UI_SET_KEYBIT, BTN_LEFT);
		ioctl(fd, UI_SET_KEYBIT, BTN_RIGHT);
		ioctl(fd, UI_SET_KEYBIT, BTN_MIDDLE);
	} else {
		for (int i = 1; i < 128; i++)
			ioctl(fd, UI_SET_KEYBIT, i);
	}
	strcpy(s.name, name);
	if (ioctl(fd, UI_DEV_SETUP, &s) || ioctl(fd, UI_DEV_CREATE) ||
	    ioctl(fd, UI_GET_SYSNAME(sizeof(sys)), sys) < 0)
		return -1;
	snprintf(cmd, sizeof(cmd), "/sys/devices/virtual/input/%s", sys);
	for (int i = 0; i < 32 && !line[0]; i++) {	/* its event device */
		char p[220];

		snprintf(p, sizeof(p), "%s/event%d/dev", cmd, i);
		f = fopen(p, "r");
		if (f) {
			snprintf(line, sizeof(line), "/dev/input/event%d", i);
			fclose(f);
		}
	}
	if (!line[0])
		return -1;
	fprintf(paths, "%s %s\n", pointer ? "pointer" : "keyboard", line);
	return fd;
}

/* ---- the keyboard ---- */

enum { K_SHIFT = 0x200, K_LAYER, K_HIDE, K_CTRL, K_ALT, K_CLOCK };	/* others: key codes, 0x100: with shift */

struct key { int x, y, w, h; char label[8]; int code; };
static struct key keys[64], *held;
static int n_keys, shown, layer_no, shift, ctrl, alt;

#define TOP 226			/* of the keyboard */

static const char *const rows[4][3] = {
	{ "qwertyuiop", "asdfghjkl", "zxcvbnm" },
	{ "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM" },
	{ "1234567890", "@#$%&-+()", "*\"':;!?" },
	{ "[]{}<>^~|`", "\\/_=.,-+*", "!?@#$%&" },
};

static int code_of(char c)
{
	static const char *const plain = "\0\0331234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./";
	static const char *const upper = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?";

	for (int i = 2; i < 54; i++) {
		if (plain[i] == c)
			return i;
		if (upper[i] == c)
			return i | 0x100;
	}
	return 0;
}

static void add(int x, int y, int w, int h, const char *label, int code)
{
	struct key *k = &keys[n_keys++];

	*k = (struct key){ x, y, w, h, "", code };
	snprintf(k->label, sizeof(k->label), "%s", label);
}

static void lay_out(void)
{
	static const struct { const char *s; int code; } top[] = {
		{ "Esc", KEY_ESC }, { "Tab", KEY_TAB }, { "Ctrl", K_CTRL }, { "Alt", K_ALT }, { "<", KEY_LEFT },
		{ "v", KEY_DOWN }, { "^", KEY_UP }, { ">", KEY_RIGHT },
		{ "Clock", K_CLOCK }, { "Hide", K_HIDE } };
	int y = TOP + 4;

	n_keys = 0;
	for (int i = 0; i < 10; i++)
		add(5 + i * 79, y, 75, 40, top[i].s, top[i].code);
	y += 44;
	for (int r = 0; r < 3; r++) {
		const char *k = rows[layer_no < 2 ? shift : layer_no][r];
		int n = strlen(k), x = r == 0 ? 5 : r == 1 ? 45 : 125;

		for (int i = 0; i < n; i++)
			add(x + i * 79, y + r * 51, 75, 47, (char[]){ k[i], 0 }, code_of(k[i]));
	}
	add(5, y + 102, 116, 47, layer_no < 2 ? "Shift" : layer_no == 2 ? "[]{}" : "123", K_SHIFT);
	add(678, y + 102, 117, 47, "Delete", KEY_BACKSPACE);
	add(5, y + 153, 116, 47, layer_no < 2 ? "123" : "abc", K_LAYER);
	add(125, y + 153, 71, 47, ",", code_of(','));
	add(200, y + 153, 316, 47, "", KEY_SPACE);
	add(520, y + 153, 71, 47, ".", code_of('.'));
	add(595, y + 153, 200, 47, "Enter", KEY_ENTER);
}

/* The panel is mounted sideways, as in clock-ui.c. */
static void put(int x, int y, uint32_t argb)
{
	if (x >= 0 && x < W && y >= 0 && y < H)
		layer[(W - 1 - x) * H + y] = argb;
}

static void draw_key(const struct key *k, int down)
{
	int on = (k->code == K_SHIFT && shift && layer_no < 2) || (k->code == K_CTRL && ctrl) || (k->code == K_ALT && alt);
	uint32_t back = down ? 0xe04c9aff : on ? 0xb02f6fc4 : 0x78101216;
	const struct font *f = &small;
	int w = 0, x;

	for (int j = 0; j < k->h; j++)
		for (int i = 0; i < k->w; i++) {
			int dx = i < 9 ? 9 - i : i >= k->w - 9 ? i - k->w + 10 : 0;
			int dy = j < 9 ? 9 - j : j >= k->h - 9 ? j - k->h + 10 : 0;

			if (dx * dx + dy * dy <= 90)
				put(k->x + i, k->y + j, back);
		}
	for (int pass = 0; pass < 2; pass++) {
		x = k->x + (k->w - w) / 2;
		for (const char *s = k->label; *s; s++)
			for (int g = 0; g < f->n; g++) {
				const struct glyph *c = &f->g[g];

				if (c->code != *s)
					continue;
				for (int j = 0; pass && j < c->h; j++)
					for (int i = 0; i < c->w; i++) {
						int a = f->data[c->off + j * c->w + i];

						if (a > 40)	/* white, solid in the middle of the stroke */
							put(x + c->dx + i, k->y + k->h / 2 + 9 + c->dy + j,
							    (uint32_t)(a > 200 ? 255 : 120 + a / 2) << 24 | 0xffffff);
					}
				if (pass)
					x += c->adv;
				else
					w += c->adv;
				break;
			}
	}
}

static void paint(void)
{
	for (int x = 0; x < W; x++)
		for (int y = TOP; y < H; y++)
			put(x, y, 0);
	if (!shown)
		return;
	lay_out();
	for (int i = 0; i < n_keys; i++)
		draw_key(&keys[i], 0);
}

static struct key *key_at(int x, int y)
{
	struct key *best = NULL;
	int least = 12;

	for (struct key *k = keys; shown && k < keys + n_keys; k++) {
		int dx = x < k->x ? k->x - x : x >= k->x + k->w ? x - k->x - k->w + 1 : 0;
		int dy = y < k->y ? k->y - y : y >= k->y + k->h ? y - k->y - k->h + 1 : 0;
		int d = dx > dy ? dx : dy;

		if (d < least) {
			least = d;
			best = k;
		}
	}
	return best;
}

static void type(int code)
{
	int up = code & 0x100;

	if (ctrl)
		emit(board, EV_KEY, KEY_LEFTCTRL, 1);
	if (alt)
		emit(board, EV_KEY, KEY_LEFTALT, 1);
	if (up)
		emit(board, EV_KEY, KEY_LEFTSHIFT, 1);
	emit(board, EV_KEY, code & 0xff, 1);
	sync_events(board);
	emit(board, EV_KEY, code & 0xff, 0);
	if (up)
		emit(board, EV_KEY, KEY_LEFTSHIFT, 0);
	if (alt)
		emit(board, EV_KEY, KEY_LEFTALT, 0);
	if (ctrl)
		emit(board, EV_KEY, KEY_LEFTCTRL, 0);
	sync_events(board);
}

static void keyboard(int on)
{
	if (on) {
		int fd = open(STATE "keyboard", O_WRONLY | O_CREAT | O_CLOEXEC, 0644);

		if (fd >= 0)
			close(fd);
	} else {
		unlink(STATE "keyboard");
	}
	if (on != shown) {
		shown = on;
		shift = ctrl = alt = layer_no = 0;
		paint();
	}
}

static void press(const struct key *k)
{
	int code = k->code;

	switch (code) {
	case K_SHIFT:
		if (layer_no < 2)
			shift = !shift;
		else
			layer_no = layer_no == 2 ? 3 : 2;
		break;
	case K_LAYER: layer_no = layer_no < 2 ? 2 : 0; break;
	case K_CTRL: ctrl = !ctrl; break;
	case K_ALT: alt = !alt; break;
	case K_HIDE: keyboard(0); return;
	case K_CLOCK:			/* the way back from every desktop */
		if (!fork()) {
			setsid();
			execl("/clock-desktop", "clock-desktop", "stop", (char *)NULL);
			_exit(127);
		}
		return;
	default:
		type(code);
		if (!shift && !ctrl && !alt) {
			draw_key(k, 0);
			return;
		}
		shift = ctrl = alt = 0;		/* they count for one key */
	}
	paint();
}

/* ---- touches ---- */

static struct { int down, x, y; } finger[5];

static void touches(void)
{
	static int most, moved, dragging, typing, lx, ly, sx, sy, wheel;
	static long began;
	static float rx, ry;
	int n = 0, x = 0, y = 0;

	for (int i = 0; i < 5; i++)
		if (finger[i].down) {
			x += finger[i].x;
			y += finger[i].y;
			n++;
		}
	if (n) {
		x /= n;
		y /= n;
	}
	if (n && !most) {			/* the first finger */
		began = ms();
		moved = dragging = wheel = 0;
		rx = ry = 0;
		held = key_at(x, y);
		typing = held != NULL;
		if (held)
			draw_key(held, 1);
	}
	if (typing) {
		if (n > 1 && !moved) {		/* several fingers are a gesture, not a key */
			draw_key(held, 0);
			typing = 0;
		} else if (n) {
			struct key *k = key_at(x, y);

			if (k != held) {
				if (held)
					draw_key(held, 0);
				held = k;
				if (held)
					draw_key(held, 1);
			}
			most = 1;
			return;
		} else {
			if (held)
				press(held);
			held = NULL;
			typing = most = 0;
			return;
		}
	}
	if (n > most) {				/* the middle jumps when a finger is added */
		most = n;
		lx = sx = x;
		ly = sy = y;
	}
	if (n == most && n) {
		int dx = x - lx, dy = y - ly;

		if (!moved && abs(x - sx) < 10 && abs(y - sy) < 10)
			return;
		if (!moved) {
			moved = 1;
			if (n == 1 && ms() - began > 450) {
				dragging = 1;
				emit(mouse, EV_KEY, BTN_LEFT, 1);
				sync_events(mouse);
			}
			dx = dy = 0;
		}
		lx = x;
		ly = y;
		if (n == 1) {
			int far = abs(dx) + abs(dy);
			float speed = dragging ? 1.0f : far > 24 ? 2.4f : far > 8 ? 1.7f : 1.0f;

			rx += dx * speed;
			ry += dy * speed;
			if ((int)rx || (int)ry) {
				emit(mouse, EV_REL, REL_X, (int)rx);
				emit(mouse, EV_REL, REL_Y, (int)ry);
				sync_events(mouse);
				rx -= (int)rx;
				ry -= (int)ry;
			}
		} else if (n == 2) {
			wheel += dy;
			while (abs(wheel) >= 22) {
				emit(mouse, EV_REL, REL_WHEEL, wheel > 0 ? 1 : -1);
				sync_events(mouse);
				wheel -= wheel > 0 ? 22 : -22;
			}
		}
	} else if (n) {
		lx = x;				/* a finger was lifted */
		ly = y;
	}
	if (n)
		return;
	if (dragging) {
		emit(mouse, EV_KEY, BTN_LEFT, 0);
		sync_events(mouse);
	} else if (!moved && most == 1) {
		click(ms() - began > 450 ? BTN_RIGHT : BTN_LEFT);
	} else if (!moved && most == 2) {
		keyboard(!shown);
	}
	most = 0;
}

int main(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : "/dev/input/event0";
	int touch = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC), slot = 0;
	struct sigaction sa = { .sa_handler = on_signal };
	FILE *paths = fopen(STATE "devices.new", "w");

	if (touch < 0 || !paths) {
		perror(touch < 0 ? path : STATE);
		return 1;
	}
	mouse = device("Clock touchpad", 1, paths);
	board = device("Clock keyboard", 0, paths);
	if (mouse < 0 || board < 0) {
		perror("clock-pad: /dev/uinput");
		return 1;
	}
	fclose(paths);

	chip = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
	ovl = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, chip, OVL);
	layer = mmap(NULL, W * H * 4, PROT_READ | PROT_WRITE, MAP_SHARED, chip, KEYS_AT);
	if (chip < 0 || ovl == MAP_FAILED || layer == MAP_FAILED) {
		perror("clock-pad: /dev/mem");
		return 1;
	}
	if (ioctl(touch, EVIOCGRAB, 1)) {	/* or the clock would react as well */
		perror("clock-pad: touch screen");
		return 1;
	}
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	signal(SIGCHLD, SIG_IGN);

	for (int i = 0; i < W * H; i++)
		layer[i] = 0;
	/* The start-up code shows the same memory on layers 1 and 2. */
	ovl[LAYER_ADDR(2) / 4] = EMPTY_AT;
	/* X does not set alpha, which layer 0 needs to be seen, so ignore it there. */
	old_con = ovl[LAYER_CON(0) / 4];
	ovl[LAYER_CON(0) / 4] = old_con & ~USE_ALPHA;
	rename(STATE "devices.new", STATE "devices");

	while (!stop) {
		struct pollfd p = { .fd = touch, .events = POLLIN };
		struct input_event e[64];
		int n, want;

		if (poll(&p, 1, 250) > 0) {
			n = read(touch, e, sizeof(e));
			if (n < 0 && errno != EAGAIN && errno != EINTR)
				break;
			for (int i = 0; i < n / (int)sizeof(e[0]); i++) {
				if (e[i].type == EV_ABS) {
					if (e[i].code == ABS_MT_SLOT)
						slot = e[i].value;
					if (slot < 0 || slot > 4)
						continue;
					if (e[i].code == ABS_MT_TRACKING_ID)
						finger[slot].down = e[i].value >= 0;
					else if (e[i].code == ABS_MT_POSITION_X)
						finger[slot].x = e[i].value;
					else if (e[i].code == ABS_MT_POSITION_Y)
						finger[slot].y = e[i].value;
				} else if (e[i].type == EV_SYN && e[i].code == SYN_REPORT) {
					touches();
				}
			}
		}
		want = !access(STATE "keyboard", F_OK);
		if (want != shown)
			keyboard(want);
	}
	shown = 0;
	for (int i = 0; i < W * H; i++)
		layer[i] = 0;
	ovl[LAYER_CON(0) / 4] = old_con;
	unlink(STATE "devices");
	return 0;
}
