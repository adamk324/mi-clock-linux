// SPDX-License-Identifier: GPL-2.0
/*
 * The mouse and keyboard of a PC, over the USB serial port. tools/control.ps1 starts
 * this and sends a line at least five times a second:
 *
 *	S<x>,<y>,<dx>,<dy>,<wheel>,<buttons>,<key>.<key>...*<sum>
 *
 * x, y: where the mouse is in the PC's window, 800x480; dx, dy: how far it went since the
 * last line; buttons: 1 left, 2 right, 4 middle; the keys that are down, as in
 * linux/input-event-codes.h; the sum of all bytes before the *, in hex. A lost line does
 * no harm, as each has all keys. Q ends it, and so do ten seconds without a line.
 *
 * With a desktop open it moves the desktop's own pointer and types on its keyboard (the
 * devices of clock-pad.c). Otherwise the left button is a finger on the clock's screen.
 * It answers @D (desktop) or @T (touch), now and then.
 */
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define TOUCH "/dev/input/event0"
static int pointer = -1, board = -1, touch = -1;
static char names[200];
static unsigned char down[128];
static int buttons, finger;

static long ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void emit(int fd, int type, int code, int value)
{
	struct input_event e = { .type = type, .code = code, .value = value };

	if (fd >= 0 && write(fd, &e, sizeof(e)) < 0)
		return;		/* the desktop has just closed */
}

static void set_buttons(int now)
{
	static const int code[3] = { BTN_LEFT, BTN_RIGHT, BTN_MIDDLE };

	for (int i = 0; i < 3; i++)
		if ((now ^ buttons) >> i & 1)
			emit(pointer, EV_KEY, code[i], now >> i & 1);
	if (now != buttons)
		emit(pointer, EV_SYN, SYN_REPORT, 0);
	buttons = now;
}

static void set_keys(const unsigned char *now)
{
	int any = 0;

	for (int i = 1; i < 128; i++)
		if (now[i] != down[i]) {
			emit(board, EV_KEY, i, now[i]);
			any = 1;
		}
	if (any)
		emit(board, EV_SYN, SYN_REPORT, 0);
	memcpy(down, now, sizeof(down));
}

static void set_finger(int on, int x, int y)
{
	if (!on && !finger)
		return;
	if (on) {
		emit(touch, EV_ABS, ABS_X, x < 0 ? 0 : x > 799 ? 799 : x);
		emit(touch, EV_ABS, ABS_Y, y < 0 ? 0 : y > 479 ? 479 : y);
	}
	if (on != finger)
		emit(touch, EV_KEY, BTN_TOUCH, on);
	emit(touch, EV_SYN, SYN_REPORT, 0);
	finger = on;
}

static void let_go(void)
{
	static const unsigned char none[128];

	set_buttons(0);
	set_keys(none);
	set_finger(0, 0, 0);
}

/* Is a desktop open, and which devices does it use? */
static void look(void)
{
	char now[200] = "", kind[16], path[64];
	FILE *f = fopen("/run/desktop/devices", "r");
	size_t n = f ? fread(now, 1, sizeof(now) - 1, f) : 0;

	now[n] = 0;
	if (f)
		fclose(f);
	if (!strcmp(now, names))
		return;
	let_go();
	if (pointer >= 0) close(pointer);
	if (board >= 0) close(board);
	pointer = board = -1;
	strcpy(names, now);
	for (char *l = strtok(now, "\n"); l; l = strtok(NULL, "\n"))
		if (sscanf(l, "%15s %63s", kind, path) == 2) {
			int fd = open(path, O_WRONLY | O_CLOEXEC);

			if (!strcmp(kind, "pointer")) pointer = fd;
			else if (!strcmp(kind, "keyboard")) board = fd;
			else if (fd >= 0) close(fd);
		}
}

static int line(char *s)
{
	unsigned char now[128] = { 0 }, sum = 0;
	int x, y, dx, dy, wheel, b, used = 0;
	char *star = strrchr(s, '*'), *k;

	if (!star)
		return 0;
	for (char *p = s; p < star; p++)
		sum += (unsigned char)*p;
	if (strtoul(star + 1, NULL, 16) != sum)
		return 0;
	*star = 0;
	if (sscanf(s, "S%d,%d,%d,%d,%d,%d,%n", &x, &y, &dx, &dy, &wheel, &b, &used) != 6 || !used)
		return 0;
	for (k = s + used; *k; ) {
		int code = strtol(k, &k, 10);

		if (code > 0 && code < 128)
			now[code] = 1;
		if (*k == '.') k++;
		else break;
	}
	if (pointer < 0) {
		set_finger(b & 1, x, y);
		return 1;
	}
	if (dx) emit(pointer, EV_REL, REL_X, dx);
	if (dy) emit(pointer, EV_REL, REL_Y, dy);
	if (wheel) emit(pointer, EV_REL, REL_WHEEL, wheel);
	if (dx || dy || wheel)
		emit(pointer, EV_SYN, SYN_REPORT, 0);
	set_buttons(b);
	set_keys(now);
	return 1;
}

int main(void)
{
	char buf[1024];
	size_t have = 0;
	long heard = ms(), looked = 0, told = 0;
	int was = -1;

	touch = open(TOUCH, O_WRONLY | O_CLOEXEC);
	while (ms() - heard < 10000) {
		struct pollfd p = { .fd = 0, .events = POLLIN };
		char *end;

		if (poll(&p, 1, 100) > 0) {
			ssize_t n = read(0, buf + have, sizeof(buf) - 1 - have);

			if (n <= 0)
				break;
			have += n;
			buf[have] = 0;
			while ((end = strpbrk(buf, "\r\n"))) {
				*end = 0;
				if (!strcmp(buf, "Q"))
					goto out;
				if (line(buf))
					heard = ms();
				have -= end + 1 - buf;
				memmove(buf, end + 1, have + 1);
			}
			if (have == sizeof(buf) - 1)
				have = 0;
		}
		if (ms() - heard > 1000)	/* a key must not stay down for ever */
			let_go();
		if (ms() - looked > 300) {
			looked = ms();
			look();
		}
		if ((pointer >= 0) != was || ms() - told > 1000) {
			was = pointer >= 0;
			told = ms();
			if (write(1, was ? "@D\n" : "@T\n", 3) < 0)
				break;
		}
	}
out:
	let_go();
	return 0;
}
