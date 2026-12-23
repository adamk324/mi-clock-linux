// SPDX-License-Identifier: GPL-2.0
/*
 * Touch interface for the Mi Smart Clock: a clock face, brightness, system
 * information, the text console and restart. It draws straight to /dev/fb0 and
 * reads touches from an input device; it needs no library but libc.
 *
 *   clock-ui [input device]      default /dev/input/event0
 *   clock-ui --text              give the screen back to the text console
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/reboot.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#define W 800			/* as the user sees it */
#define H 480
#define LIGHT "/sys/class/backlight/backlight/"

struct glyph { int code, off, w, h, dx, dy, adv; };
struct font { const struct glyph *g; int n; const unsigned char *data; int ascent, descent; };
#include "font.h"

enum { BLACK = 0x000000, WHITE = 0xffffff, GREY = 0x9aa0a6, CARD = 0x1e2126,
       PRESSED = 0x3a4048, ACCENT = 0x4c9aff, RED = 0xd64545, RED_PRESSED = 0xf06a6a };

/*
 * The panel is mounted sideways: column x of the picture is row W-1-x of the
 * framebuffer. Pictures are drawn in memory in that layout, then copied.
 */
static uint32_t back[W][H], shown[W][H];
static uint8_t *fb;
static int fb_pitch, tty = -1;
static int dim = 256;		/* used only when there is no backlight driver */

static void put(int x, int y, uint32_t c, int a)
{
	uint32_t *p, o;
	int r, g, b;

	if (x < 0 || x >= W || y < 0 || y >= H || a <= 0)
		return;
	p = &back[W - 1 - x][y];
	if (a >= 255) {
		*p = c;
		return;
	}
	o = *p;
	r = ((c >> 16 & 255) * a + (o >> 16 & 255) * (255 - a)) / 255;
	g = ((c >> 8 & 255) * a + (o >> 8 & 255) * (255 - a)) / 255;
	b = ((c & 255) * a + (o & 255) * (255 - a)) / 255;
	*p = r << 16 | g << 8 | b;
}

/* Filled rectangle with round corners; the edge is smoothed. */
static void box(int x, int y, int w, int h, int r, uint32_t c)
{
	for (int j = 0; j < h; j++)
		for (int i = 0; i < w; i++) {
			int dx = i < r ? 2 * (r - i) - 1 : i >= w - r ? 2 * (i - w + r) + 1 : 0;
			int dy = j < r ? 2 * (r - j) - 1 : j >= h - r ? 2 * (j - h + r) + 1 : 0;
			int a = 255;

			if (dx && dy) {		/* distances are doubled, so d2 is 4 d^2 */
				int d2 = dx * dx + dy * dy, in = 2 * r - 1, out = 2 * r + 1;

				if (d2 >= out * out)
					continue;
				if (d2 > in * in)
					a = 255 * (out * out - d2) / (out * out - in * in);
			}
			put(x + i, y + j, c, a);
		}
}

static const struct glyph *find(const struct font *f, int code)
{
	for (int i = 0; i < f->n; i++)
		if (f->g[i].code == code)
			return &f->g[i];
	return NULL;
}

static int width(const struct font *f, const char *s)
{
	int w = 0;

	for (; *s; s++) {
		const struct glyph *g = find(f, *s);

		w += g ? g->adv : 0;
	}
	return w;
}

/* y is the baseline. */
static void text(const struct font *f, int x, int y, const char *s, uint32_t c)
{
	for (; *s; s++) {
		const struct glyph *g = find(f, *s);

		if (!g)
			continue;
		for (int j = 0; j < g->h; j++)
			for (int i = 0; i < g->w; i++)
				put(x + g->dx + i, y + g->dy + j, c,
				    f->data[g->off + j * g->w + i]);
		x += g->adv;
	}
}

static void centred(const struct font *f, int x, int y, const char *s, uint32_t c)
{
	text(f, x - width(f, s) / 2, y, s, c);
}

/* The clock's display blends by alpha: every pixel needs alpha 0xff. */
static void flush(int all)
{
	static int last_dim = 256;
	uint32_t row[H];

	all |= dim != last_dim;
	last_dim = dim;
	for (int r = 0; r < W; r++) {
		if (!all && !memcmp(back[r], shown[r], sizeof(row)))
			continue;
		memcpy(shown[r], back[r], sizeof(row));
		for (int i = 0; i < H; i++) {
			uint32_t p = back[r][i];

			row[i] = 0xff000000 | ((p >> 16 & 255) * dim >> 8) << 16 |
				 ((p >> 8 & 255) * dim >> 8) << 8 | ((p & 255) * dim >> 8);
		}
		memcpy(fb + r * fb_pitch, row, sizeof(row));
	}
}

static int read_line(const char *path, char *buf, int size)
{
	FILE *f = fopen(path, "r");
	char *ok;

	buf[0] = 0;
	if (!f)
		return 0;
	ok = fgets(buf, size, f);
	fclose(f);
	buf[strcspn(buf, "\n")] = 0;
	return ok != NULL;
}

/* ---- brightness, 1 to 100 ---- */

static int light_max, level = 70;

static void light_init(void)
{
	char s[32];

	if (read_line(LIGHT "max_brightness", s, sizeof(s)))
		light_max = atoi(s);
	if (light_max > 0 && read_line(LIGHT "brightness", s, sizeof(s)))
		level = atoi(s) * 100 / light_max;
	else
		level = 100;
}

static void light_set(int percent)
{
	level = percent < 5 ? 5 : percent > 100 ? 100 : percent;
	if (light_max > 0) {
		int v = (level * light_max + 50) / 100;
		FILE *f = fopen(LIGHT "brightness", "w");

		if (f) {
			fprintf(f, "%d\n", v ? v : 1);	/* never fully dark */
			fclose(f);
		}
	} else {
		dim = 256 * level / 100;
	}
}

/* ---- screens ---- */

enum screen { HOME, LIGHTS, INFO, RESTART, CONSOLE };
enum action { NONE, GO_HOME, GO_LIGHTS, GO_INFO, GO_CONSOLE, GO_RESTART, DO_RESTART, SLIDER };

struct button { int x, y, w, h; const char *label; enum action act; uint32_t col, down; };

static const struct button home[] = {
	{ 32, 344, 172, 100, "Brightness", GO_LIGHTS, CARD, PRESSED },
	{ 220, 344, 172, 100, "Info", GO_INFO, CARD, PRESSED },
	{ 408, 344, 172, 100, "Console", GO_CONSOLE, CARD, PRESSED },
	{ 596, 344, 172, 100, "Restart", GO_RESTART, CARD, PRESSED },
	{ 0 } };
static const struct button lights[] = {
	{ 60, 170, 680, 120, NULL, SLIDER, 0, 0 },
	{ 290, 356, 220, 88, "Back", GO_HOME, CARD, PRESSED }, { 0 } };
static const struct button info[] = {
	{ 290, 372, 220, 80, "Back", GO_HOME, CARD, PRESSED }, { 0 } };
static const struct button restart[] = {
	{ 90, 300, 290, 110, "Cancel", GO_HOME, CARD, PRESSED },
	{ 420, 300, 290, 110, "Restart", DO_RESTART, RED, RED_PRESSED }, { 0 } };
static const struct button console[] = { { 0 } };
static const struct button *const buttons[] = { home, lights, info, restart, console };

#define TRACK_X 100
#define TRACK_W 600

static enum screen now = HOME;
static const struct button *held;	/* the button the finger went down on */
static int over;			/* and whether it is still on it */

static const struct button *hit(int x, int y)
{
	for (const struct button *b = buttons[now]; b->w; b++)
		if (x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h)
			return b;
	return NULL;
}

static void line(int n, const char *name, const char *fmt, ...)
{
	char s[96];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(s, sizeof(s), fmt, ap);
	va_end(ap);
	text(&small, 90, 108 + n * 42, name, GREY);
	text(&small, 290, 108 + n * 42, s, WHITE);
}

static void draw_info(void)
{
	char s[128], usb[64] = "not connected";
	struct utsname u;
	struct sysinfo si;
	long total = 0, avail = 0, up;
	FILE *f = fopen("/proc/meminfo", "r");

	while (f && fgets(s, sizeof(s), f)) {
		sscanf(s, "MemTotal: %ld", &total);
		sscanf(s, "MemAvailable: %ld", &avail);
	}
	if (f)
		fclose(f);
	uname(&u);
	sysinfo(&si);
	up = si.uptime;
	f = popen("cat /sys/class/udc/*/state 2>/dev/null", "r");
	if (f) {
		if (fgets(s, sizeof(s), f) && !strncmp(s, "configured", 10))
			strcpy(usb, "connected to a computer");
		pclose(f);
	}

	centred(&mid, W / 2, 58, "System", WHITE);
	line(0, "Kernel", "Linux %s, %s", u.release, u.machine);
	line(1, "Processor", "%ld of 4 cores, load %.2f",
	     sysconf(_SC_NPROCESSORS_ONLN), si.loads[0] / 65536.0);
	line(2, "Memory", "%ld of %ld MB free", avail / 1024, total / 1024);
	line(3, "Running for", "%ld h %02ld min %02ld s", up / 3600, up / 60 % 60, up % 60);
	line(4, "USB", "%s", usb);
	line(5, "Brightness", light_max > 0 ? "%d%%" : "%d%% (picture only)", level);
}

static void draw(int all)
{
	time_t t = time(NULL);
	struct tm tm = *localtime(&t);
	char s[64];

	if (now == CONSOLE)
		return;
	memset(back, 0, sizeof(back));

	switch (now) {
	case HOME:
		if (tm.tm_year < 120) {		/* the time is not set */
			centred(&big, W / 2, 210, "--:--", WHITE);
			centred(&small, W / 2, 280, "The time is not set", GREY);
			break;
		}
		strftime(s, sizeof(s), "%H:%M", &tm);
		centred(&big, W / 2, 210, s, WHITE);
		strftime(s, sizeof(s), "%A, %e %B %Y", &tm);
		centred(&mid, W / 2, 285, s, GREY);
		box(250, 312, 5 * tm.tm_sec + 5, 4, 2, ACCENT);	/* seconds */
		break;
	case LIGHTS: {
		int x = TRACK_X + TRACK_W * level / 100;

		snprintf(s, sizeof(s), "Brightness %d%%", level);
		centred(&mid, W / 2, 110, s, WHITE);
		box(TRACK_X, 218, TRACK_W, 24, 12, CARD);
		box(TRACK_X, 218, x - TRACK_X, 24, 12, ACCENT);
		box(x - 32, 198, 64, 64, 32, WHITE);
		break;
	}
	case INFO:
		draw_info();
		break;
	case RESTART:
		centred(&mid, W / 2, 130, "Restart the clock?", WHITE);
		centred(&small, W / 2, 190, "Linux runs from memory, so Android starts again.", GREY);
		centred(&small, W / 2, 228, "Files saved in Linux are lost.", GREY);
		break;
	default:
		break;
	}

	for (const struct button *b = buttons[now]; b->w; b++)
		if (b->label) {
			box(b->x, b->y, b->w, b->h, 22, b == held && over ? b->down : b->col);
			centred(&small, b->x + b->w / 2, b->y + b->h / 2 + 9, b->label, WHITE);
		}
	flush(all);
}

static void text_mode(int on)
{
	if (tty >= 0)
		ioctl(tty, KDSETMODE, on ? KD_TEXT : KD_GRAPHICS);
}

static void act(enum action a)
{
	switch (a) {
	case GO_HOME: now = HOME; break;
	case GO_LIGHTS: now = LIGHTS; break;
	case GO_INFO: now = INFO; break;
	case GO_RESTART: now = RESTART; break;
	case GO_CONSOLE: now = CONSOLE; text_mode(1); break;
	case DO_RESTART: sync(); reboot(RB_AUTOBOOT); break;
	default: break;
	}
}

/* what: 1 down, 0 moved, -1 up */
static void finger(int what, int x, int y)
{
	static int leaving;

	if (now == CONSOLE) {		/* any tap comes back */
		if (what == 1)
			leaving = 1;
		if (what == -1 && leaving) {
			leaving = 0;
			now = HOME;
			text_mode(0);
			draw(1);
		}
		return;
	}
	if (what == 1)
		held = hit(x, y);
	over = held && hit(x, y) == held;
	if (held && held->act == SLIDER) {
		if (what >= 0)
			light_set((x - TRACK_X) * 100 / TRACK_W);
	} else if (what == -1 && over) {
		enum action a = held->act;

		held = NULL;
		act(a);
	}
	if (what == -1)
		held = NULL;
	draw(0);
}

static void quit(int sig)
{
	text_mode(1);
	_exit(sig ? 128 + sig : 0);
}

int main(int argc, char **argv)
{
	const char *input = argc > 1 ? argv[1] : "/dev/input/event0";
	struct fb_var_screeninfo v;
	struct fb_fix_screeninfo fix;
	int in = -1, fd, x = 0, y = 0, down = 0, was = 0;

	tty = open("/dev/tty0", O_RDWR);
	if (argc > 1 && !strcmp(argv[1], "--text"))
		quit(0);

	fd = open("/dev/fb0", O_RDWR);
	if (fd < 0 || ioctl(fd, FBIOGET_VSCREENINFO, &v) || ioctl(fd, FBIOGET_FSCREENINFO, &fix)) {
		perror("/dev/fb0");
		return 1;
	}
	if (v.xres != H || v.yres != W || v.bits_per_pixel != 32) {
		fprintf(stderr, "unexpected screen: %ux%u, %u bits\n", v.xres, v.yres, v.bits_per_pixel);
		return 1;
	}
	fb_pitch = fix.line_length;
	fb = mmap(NULL, fb_pitch * W, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (fb == MAP_FAILED) {
		perror("mmap");
		return 1;
	}
	signal(SIGTERM, quit);
	signal(SIGINT, quit);
	light_init();
	text_mode(0);
	draw(1);

	for (;;) {
		struct input_event e[32];
		struct pollfd p;
		struct timespec ts;
		int n;

		if (in < 0)
			in = open(input, O_RDWR | O_NONBLOCK | O_CLOEXEC);
		clock_gettime(CLOCK_REALTIME, &ts);
		p = (struct pollfd){ .fd = in, .events = POLLIN };
		n = poll(&p, 1, 1001 - ts.tv_nsec / 1000000);	/* to the next second */
		if (n <= 0) {
			if (!held)
				draw(0);
			continue;
		}
		n = read(in, e, sizeof(e));
		if (n < 0 && (errno == EAGAIN || errno == EINTR))
			continue;
		if (n <= 0) {			/* the device went away */
			close(in);
			in = -1;
			sleep(1);
			continue;
		}
		for (int i = 0; i < n / (int)sizeof(e[0]); i++) {
			if (e[i].type == EV_ABS && e[i].code == ABS_X)
				x = e[i].value;
			else if (e[i].type == EV_ABS && e[i].code == ABS_Y)
				y = e[i].value;
			else if (e[i].type == EV_KEY && e[i].code == BTN_TOUCH)
				down = e[i].value;
			else if (e[i].type == EV_SYN && e[i].code == SYN_REPORT) {
				if (down || was)
					finger(down - was, x, y);
				was = down;
			}
		}
	}
}
