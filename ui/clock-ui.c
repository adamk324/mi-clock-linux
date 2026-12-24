// SPDX-License-Identifier: GPL-2.0
/*
 * Touch interface for the Mi Smart Clock: clock faces and a menu with brightness, volume, Wi-Fi, system
 * information, updates, the text console and restart. The volume buttons work on
 * every screen, and the middle (power) button turns the screen off and on. It draws straight to /dev/fb0 and
 * reads touches from an input device; it needs no library but libc.
 *
 *   clock-ui [input device]      default /dev/input/event0
 *   clock-ui --text              give the screen back to the text console
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <math.h>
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
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define W 800			/* as the user sees it */
#define H 480
#define LIGHT "/sys/class/backlight/backlight/"

struct glyph { int code, off, w, h, dx, dy, adv; };
struct font { const struct glyph *g; int n; const unsigned char *data; int ascent, descent; };
#include "font.h"

enum { BLACK = 0x000000, WHITE = 0xffffff, GREY = 0x9aa0a6, CARD = 0x1e2126,
       PRESSED = 0x3a4048, DIM = 0x4a4f56, ACCENT = 0x4c9aff, RED = 0xd64545, RED_PRESSED = 0xf06a6a };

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
	/* All but the corners is plain: fill it in one go, along the rows of memory. */
	for (int i = 0; i < w; i++) {
		int side = i < r || i >= w - r, x1 = x + i;
		int from = y + (side ? r : 0), to = y + h - (side ? r : 0);

		if (x1 < 0 || x1 >= W)
			continue;
		for (int k = from < 0 ? 0 : from; k < to && k < H; k++)
			back[W - 1 - x1][k] = c;
	}
	for (int j = 0; j < h; j++)
		for (int i = 0; i < w; i++) {
			if (j >= r && j < h - r)
				break;
			if (i == r && w > 2 * r)
				i = w - r;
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

/* The next character of UTF-8 text; characters the font lacks become a "?". */
static const struct glyph *next_glyph(const struct font *f, const char **s)
{
	const unsigned char *p = (const unsigned char *)*s;
	int more = p[0] >= 0xf0 ? 3 : p[0] >= 0xe0 ? 2 : p[0] >= 0xc0 ? 1 : 0;
	int code = more ? p[0] & (0x3f >> more) : p[0];
	const struct glyph *g;

	for (p++; more-- && (*p & 0xc0) == 0x80; p++)
		code = code << 6 | (*p & 0x3f);
	*s = (const char *)p;
	switch (code) {
	case 0xa0: code = ' '; break;		/* no-break space */
	case 0x2010 ... 0x2015: code = '-'; break;
	case 0xb7: case 0x2022: code = '-'; break;
	}
	g = find(f, code);
	return g ? g : find(f, '?');
}

static int width(const struct font *f, const char *s)
{
	int w = 0;

	while (*s) {
		const struct glyph *g = next_glyph(f, &s);

		w += g ? g->adv : 0;
	}
	return w;
}

/* y is the baseline. */
static void text(const struct font *f, int x, int y, const char *s, uint32_t c)
{
	while (*s) {
		const struct glyph *g = next_glyph(f, &s);

		if (!g)
			continue;
		for (int j = 0; j < g->h; j++)
			for (int i = 0; i < g->w; i++)
				put(x + g->dx + i, y + g->dy + j, c,
				    f->data[g->off + j * g->w + i]);
		x += g->adv;
	}
}

/* The text, or as much of it as fits with "..." after it. */
static const char *fit(const struct font *f, const char *s, int most)
{
	static char t[256];
	int n;

	snprintf(t, sizeof(t) - 4, "%s", s);
	n = strlen(t);
	while (n && width(f, t) > most) {
		do
			n--;
		while (n && (s[n] & 0xc0) == 0x80);
		while (n && s[n - 1] == ' ')
			n--;
		strcpy(t + n, "\xe2\x80\xa6");
	}
	return t;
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

/* Erase a password so that the compiler cannot leave it out. */
static void wipe(void *p, size_t n)
{
	for (volatile char *c = p; n--; c++)
		*c = 0;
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

/* The light only: the panel and the interface go on. */
static int dark;		/* the screen is off */

static void screen_on(int on)
{
	FILE *f = fopen(LIGHT "bl_power", "w");

	dark = !on;
	if (f) {
		fprintf(f, "%d\n", on ? 0 : 4);
		fclose(f);
	}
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

static void light_init(void)
{
	char s[32];

	if (read_line(LIGHT "max_brightness", s, sizeof(s)))
		light_max = atoi(s);
	if (light_max > 0 && read_line(LIGHT "brightness", s, sizeof(s)))
		level = atoi(s) * 100 / light_max;
	else
		level = 100;
	if (read_line("/etc/clock/brightness", s, sizeof(s)) && atoi(s) > 0)
		light_set(atoi(s));
}

static void light_save(void)
{
	FILE *f;

	mkdir("/etc/clock", 0755);
	f = fopen("/etc/clock/brightness", "w");
	if (f) {
		fprintf(f, "%d\n", level);
		fclose(f);
	}
}

/* ---- commands that take a while, one at a time ---- */

static struct { pid_t pid; int fd, len, code; char out[65536]; } job = { .fd = -1 };

/* Lines a and b, if any, go to the command's input: arguments would show in ps. */
static const char *job_what;		/* a second argument for the next job */

static int job_start(const char *path, const char *arg, const char *a, const char *b)
{
	int in[2], out[2];

	if (job.fd >= 0 || pipe2(in, O_CLOEXEC))
		return -1;
	if (pipe2(out, O_CLOEXEC)) {
		close(in[0]);
		close(in[1]);
		return -1;
	}
	job.pid = fork();
	if (!job.pid) {
		setpgid(0, 0);			/* job_stop() ends the whole group */
		dup2(in[0], 0);
		dup2(out[1], 1);
		dup2(out[1], 2);
		execl(path, path, arg, job_what, (char *)NULL);	/* both may be NULL */
		_exit(127);
	}
	job_what = NULL;
	setpgid(job.pid, job.pid);
	close(in[0]);
	close(out[1]);
	if (a)
		dprintf(in[1], "%s\n%s\n", a, b);
	close(in[1]);
	job.fd = out[0];
	job.len = 0;
	return 0;
}

/* Returns 1 when the command has ended. */
static int job_read(void)
{
	char drop[512];
	int room = sizeof(job.out) - 1 - job.len, status;
	int n = room ? read(job.fd, job.out + job.len, room) : read(job.fd, drop, sizeof(drop));

	if (n > 0) {
		job.len += room ? n : 0;
		return 0;
	}
	close(job.fd);
	job.fd = -1;
	job.out[job.len] = 0;
	waitpid(job.pid, &status, 0);
	job.code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	return 1;
}

static void job_stop(void)
{
	if (job.fd < 0)
		return;
	kill(-job.pid, SIGTERM);
	close(job.fd);
	job.fd = -1;
	waitpid(job.pid, NULL, 0);
}

/* ---- Wi-Fi ---- */

struct net { char ssid[33]; int signal, locked; };
static struct net nets[40];
static int n_nets, page, scanned;	/* scanned: 0 not yet, 1 done, -1 failed */
static char joined[33];			/* the network we are on */

static struct net chosen;
static char password[64], message[2][80];
static int reveal, result;		/* result: 0 busy, 1 connected, -1 failed */
static enum { LOWER, UPPER, DIGITS, SYMBOLS } layer;

/* iw writes unusual bytes in names as \xNN. */
static void unescape(char *to, const char *from)
{
	int n = 0, v;

	while (*from && n < 32) {
		if (from[0] == '\\' && from[1] == 'x' && sscanf(from + 2, "%2x", &v) == 1) {
			to[n++] = v;
			from += 4;
		} else {
			to[n++] = *from++;
		}
	}
	to[n] = 0;
}

static void add_net(const struct net *new)
{
	int i;

	if (!new->ssid[0])
		return;				/* hidden */
	for (i = 0; i < n_nets; i++)
		if (!strcmp(nets[i].ssid, new->ssid)) {
			if (nets[i].signal >= new->signal)
				return;		/* another transmitter, weaker */
			memmove(&nets[i], &nets[i + 1], (n_nets - i - 1) * sizeof(nets[0]));
			n_nets--;
			break;
		}
	if (n_nets == (int)(sizeof(nets) / sizeof(nets[0])))
		n_nets--;
	for (i = n_nets; i > 0 && nets[i - 1].signal < new->signal; i--)
		nets[i] = nets[i - 1];
	nets[i] = *new;
	n_nets++;
}

/* Output of "iw dev wlan0 link", then of "iw dev wlan0 scan". */
static void parse_scan(char *out)
{
	struct net cur = { .signal = -100 };
	int in_scan = 0;

	n_nets = 0;
	joined[0] = 0;
	for (char *l = strtok(out, "\n"); l; l = strtok(NULL, "\n")) {
		while (*l == '\t' || *l == ' ')
			l++;
		if (!strncmp(l, "BSS ", 4) && strchr(l, '(')) {
			if (in_scan)
				add_net(&cur);
			in_scan = 1;
			memset(&cur, 0, sizeof(cur));
			cur.signal = -100;
		} else if (!strncmp(l, "SSID: ", 6)) {
			unescape(in_scan ? cur.ssid : joined, l + 6);
		} else if (in_scan && !strncmp(l, "signal: ", 8)) {
			cur.signal = atoi(l + 8);
		} else if (in_scan && (!strncmp(l, "RSN:", 4) || !strncmp(l, "WPA:", 4) ||
				       (!strncmp(l, "capability:", 11) && strstr(l, "Privacy")))) {
			cur.locked = 1;
		}
	}
	if (in_scan)
		add_net(&cur);
}

static int bars(int signal)
{
	return signal >= -60 ? 3 : signal >= -72 ? 2 : 1;
}

/* Signal of the current connection in dBm, or 0 when there is none. */
static int link_signal(void)
{
	char s[256];
	float level;
	FILE *f;
	int dbm = 0;

	if (!read_line("/sys/class/net/wlan0/operstate", s, sizeof(s)) || strcmp(s, "up"))
		return 0;
	f = fopen("/proc/net/wireless", "r");
	while (f && fgets(s, sizeof(s), f))
		if (sscanf(s, " wlan0: %*s %*f %f", &level) == 1)
			dbm = level;
	if (f)
		fclose(f);
	return dbm < 0 ? dbm : -60;
}

static int root(int v)
{
	int r = 0;

	while ((r + 1) * (r + 1) <= v)
		r++;
	return r;
}

/* The usual fan: a dot and three arcs. x, y is the dot; on: how many are lit. */
static void fan(int x, int y, int on, uint32_t colour)
{
	for (int j = -34; j <= 4; j++)
		for (int i = -28; i <= 28; i++) {
			int d = root(256 * (i * i + j * j));	/* 16 times the distance */

			for (int k = 0; k < 4; k++) {
				int mid = k * 10 * 16, half = k ? 40 : 64;
				int off = abs(d - mid);

				if (off < half + 16 && (!k || -j >= abs(i)))
					put(x + i, y + j, k <= on ? colour : DIM,
					    off <= half ? 255 : 255 * (half + 16 - off) / 16);
			}
		}
}

/* Like system(), but it always takes this system's shell. */
static void shell(const char *command)
{
	pid_t pid = fork();

	if (!pid) {
		execl("/bin/sh", "sh", "-c", command, (char *)NULL);
		_exit(127);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
}

/* ---- volume ---- */

#define LOUDEST 10		/* steps of 2 dB; 0 is silent */
static int volume = 4;
static time_t volume_until;	/* show the bar until then */

static void volume_read(void)
{
	char s[16];

	if (read_line("/etc/clock/volume", s, sizeof(s)))
		volume = atoi(s) < 0 ? 0 : atoi(s) > LOUDEST ? LOUDEST : atoi(s);
}

static void volume_set(int to)
{
	char s[64];

	to = to < 0 ? 0 : to > LOUDEST ? LOUDEST : to;
	if (to == volume)
		return;
	volume = to;
	snprintf(s, sizeof(s), "/clock-sound volume %d > /dev/null 2>&1", volume);
	shell(s);
}

/* ---- updates ---- */

static enum { CHECKING, NEWEST, AVAILABLE, INSTALLING, UPDATE_FAILED } update;
static int build, next_build;
static char update_text[80];

/* The system looks for updates now and then, and leaves the answer here. */
static int update_waiting(void)
{
	char s[64];

	return read_line("/run/update", s, sizeof(s)) && !strncmp(s, "new ", 4);
}

/* The last line so far, for the progress of an update. */
static void last_line(char *to, int size)
{
	int end = job.len, start;

	while (end > 0 && job.out[end - 1] == '\n')
		end--;
	for (start = end; start > 0 && job.out[start - 1] != '\n'; start--)
		;
	snprintf(to, size, "%.*s", end - start, job.out + start);
}

/* ---- installation on the clock's storage ---- */

static enum { EXPLAIN, SURE, SETTING_UP, SET_UP, SETUP_FAILED } setup;
static char setup_text[80];

static int installed(void)
{
	return !access("/etc/clock/installed", F_OK);
}

/* Started from the recovery partition: a system in memory, to install or repair */
static int rescue(void)
{
	static int is = -1;
	char s[1024];

	if (is < 0)
		is = read_line("/proc/cmdline", s, sizeof(s)) && strstr(s, "from-recovery");
	return is;
}

static int can_install(void)
{
	char s[16];

	return !installed() && read_line("/run/disk", s, sizeof(s)) && !strcmp(s, "possible");
}

/* ---- Bluetooth: /clock-bluetooth does the work and leaves its state in files ---- */

#define BT "/run/bluetooth/"

static struct {
	int playing, position, length;		/* seconds */
	time_t read;
	char app[64], title[200], artist[200], album[200], device[100];
} song;
static int bt_on, bt_pairing, bt_busy;		/* bt_busy: waiting for it to turn on or off */
static time_t bt_since;
static char bt_code[16], bt_message[100];

/* Run in the background, also when this screen is left. */
static void run(const char *command)
{
	char s[200];

	snprintf(s, sizeof(s), "setsid sh -c '%s' > /dev/null 2>&1 < /dev/null &", command);
	shell(s);
}

static void bt_read(void)
{
	char s[256];
	FILE *f = fopen(BT "now", "r");
	int on = !access(BT "ready", F_OK);
	static struct timespec last;
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	if (last.tv_sec && (t.tv_sec - last.tv_sec) * 1000 + (t.tv_nsec - last.tv_nsec) / 1000000 < 300) {
		if (f)
			fclose(f);
		return;
	}
	last = t;

	if (!strncmp(bt_message, "Getting", 7))	/* programs; that takes longer */
		bt_since = time(NULL);
	if (on != bt_on || time(NULL) > bt_since + 40 || !access("/run/bluetooth.failed", F_OK))
		bt_busy = 0;
	bt_on = on;
	bt_pairing = !access(BT "pairing", F_OK);
	read_line(BT "code", bt_code, sizeof(bt_code));
	read_line("/run/bluetooth.message", bt_message, sizeof(bt_message));
	memset(&song, 0, sizeof(song));
	read_line(BT "device", song.device, sizeof(song.device));
	while (f && fgets(s, sizeof(s), f)) {
		char *v = strchr(s, ' ');

		s[strcspn(s, "\n")] = 0;
		if (!v)
			continue;
		*v++ = 0;
		if (!strcmp(s, "app"))
			snprintf(song.app, sizeof(song.app), "%s", v);
		else if (!strcmp(s, "title"))
			snprintf(song.title, sizeof(song.title), "%s", v);
		else if (!strcmp(s, "artist"))
			snprintf(song.artist, sizeof(song.artist), "%s", v);
		else if (!strcmp(s, "album"))
			snprintf(song.album, sizeof(song.album), "%s", v);
		else if (!strcmp(s, "position"))
			song.position = atoi(v) / 1000;
		else if (!strcmp(s, "length"))
			song.length = atoi(v) / 1000;
		else if (!strcmp(s, "status"))
			song.playing = !strcmp(v, "playing");
		else if (!strcmp(s, "read"))
			song.read = atol(v);
	}
	if (f)
		fclose(f);
}

/* ---- screens ---- */

enum screen { HOME, MENU, FACES, SONG, BLUETOOTH, DESKTOP, LIGHTS, WIFI, KEYS, JOIN, INFO, UPDATE, SETUP, RESTART, CONSOLE };
enum action { NONE, GO_HOME, GO_MENU, GO_FACES, GO_BLUETOOTH, GO_DESKTOP, GO_SONG, BT_SWITCH, BT_PAIR,
	      BT_YES, BT_NO, PREVIOUS, PLAY, NEXT, GO_LIGHTS, GO_WIFI, GO_INFO, GO_CONSOLE, GO_RESTART, DO_RESTART,
	      GO_UPDATE, INSTALL, GO_SETUP, CONTINUE, ERASE_ANDROID, SLIDER, VOLUME, RESCAN, NEXT_PAGE, SHOW, SHIFT, LAYER, ERASE, CONNECT, RETRY,
	      OPEN_DESKTOP = 0x60, SET_FACE = 0x80, PICK = 0x100, KEY = 0x200 };

struct button { int x, y, w, h; char label[16]; int act; uint32_t col, down; };

#define TRACK_X 100
#define TRACK_W 600
#define ROWS 4

static enum screen now = HOME;
static time_t menu_until;		/* the menu closes by itself */

/* Desktops: programs in windows. /clock-desktop knows them, and runs them. */
#define DESKTOPS 5
static struct { char id[32], name[40]; int there; } desks[DESKTOPS];
static int n_desks, desk;		/* desk: the one being installed or running */
static enum { LISTING, CHOOSING, ADDING, RUNNING } desk_state;
static char desk_text[100];

static time_t quiet_since;		/* no music since then */
static int song_seen;			/* the song's screen has opened for this music */

/* ---- clock faces ---- */

enum { DIGITAL, ANALOG, WORDS, NIGHT, N_FACES };
static const char *const face_name[N_FACES] = { "Digital", "Analog", "Words", "Night" };
static int face;

#define THUMB_W 280
#define THUMB_H 168
static uint32_t thumb[N_FACES][THUMB_H][THUMB_W];

static void face_set(int to)
{
	FILE *f;

	face = (to + N_FACES) % N_FACES;
	mkdir("/etc/clock", 0755);
	f = fopen("/etc/clock/face", "w");
	if (f) {
		fprintf(f, "%s\n", face_name[face]);
		fclose(f);
	}
}

static void face_read(void)
{
	char s[32];

	if (read_line("/etc/clock/face", s, sizeof(s)))
		for (int i = 0; i < N_FACES; i++)
			if (!strcmp(s, face_name[i]))
				face = i;
}

/* A line with round ends and smooth edges; half is half its width. */
static void stroke(float x0, float y0, float x1, float y1, float half, uint32_t c)
{
	float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
	int left = fminf(x0, x1) - half - 1, right = fmaxf(x0, x1) + half + 1;
	int top = fminf(y0, y1) - half - 1, bottom = fmaxf(y0, y1) + half + 1;

	for (int y = top; y <= bottom; y++)
		for (int x = left; x <= right; x++) {
			float t = len2 > 0 ? ((x - x0) * dx + (y - y0) * dy) / len2 : 0;
			float d;

			t = t < 0 ? 0 : t > 1 ? 1 : t;
			d = half + 0.5f - hypotf(x - x0 - t * dx, y - y0 - t * dy);
			if (d > 0)
				put(x, y, c, d >= 1 ? 255 : 255 * d);
		}
}

/* From one distance to another from the middle of the dial; turn: 0 to 1, from 12. */
static void ray(int x, int y, float turn, float from, float to, float half, uint32_t c)
{
	float s = sinf(turn * 6.2831853f), k = -cosf(turn * 6.2831853f);

	stroke(x + s * from, y + k * from, x + s * to, y + k * to, half, c);
}

static void draw_analog(const struct tm *tm)
{
	static const struct { const char *s; int x, y; } n[] = {
		{ "12", 0, -138 }, { "3", 152, 14 }, { "6", 0, 166 }, { "9", -152, 14 } };
	float min = tm->tm_min + tm->tm_sec / 60.0f;
	int x = 290, y = 240;
	char s[32];

	for (int i = 0; i < 60; i++)
		ray(x, y, i / 60.0f, i % 5 ? 208 : 194, 214, i % 5 ? 1 : 3, i % 5 ? DIM : WHITE);
	for (int i = 0; i < 4; i++)
		centred(&mid, x + n[i].x, y + n[i].y, n[i].s, GREY);
	ray(x, y, (tm->tm_hour % 12 + min / 60) / 12, 0, 112, 7, WHITE);
	ray(x, y, min / 60, 0, 172, 5, WHITE);
	ray(x, y, tm->tm_sec / 60.0f, -30, 186, 1.5f, ACCENT);
	box(x - 11, y - 11, 23, 23, 11, ACCENT);
	strftime(s, sizeof(s), "%A", tm);
	centred(&mid, 660, 232, s, WHITE);
	strftime(s, sizeof(s), "%e %B", tm);
	centred(&small, 660, 276, s[0] == ' ' ? s + 1 : s, GREY);
}

static void draw_words(const struct tm *tm)
{
	static const char *const hours[] = { "twelve", "one", "two", "three", "four", "five", "six",
		"seven", "eight", "nine", "ten", "eleven" };
	static const char *const part[] = { "", "five", "ten", "quarter", "twenty", "twenty five", "half" };
	int five = (tm->tm_min * 60 + tm->tm_sec + 150) / 300;	/* the nearest five minutes */
	int late = five > 6;
	const char *hour = hours[(tm->tm_hour + late) % 12];
	char s[64];

	centred(&mid, W / 2, 112, "It is", GREY);
	if (five % 12 == 0) {
		centred(&word, W / 2, 224, hour, WHITE);
		centred(&word, W / 2, 334, "o'clock", ACCENT);
	} else {
		centred(&word, W / 2, 224, part[late ? 12 - five : five], WHITE);
		snprintf(s, sizeof(s), "%s %s", late ? "to" : "past", hour);
		centred(&word, W / 2, 334, s, ACCENT);
	}
	strftime(s, sizeof(s), "%A, %e %B", tm);
	centred(&small, W / 2, 432, s, GREY);
}

static void draw_face(int which)
{
	time_t t = time(NULL);
	struct tm tm = *localtime(&t);
	uint32_t colour = which == NIGHT ? 0x8a1a10 : WHITE;
	char s[64];

	if (tm.tm_year < 120) {			/* the time is not set */
		centred(&big, W / 2, 300, "--:--", colour);
		centred(&small, W / 2, 390, "The time is not set", which == NIGHT ? colour : GREY);
		return;
	}
	if (which == ANALOG) {
		draw_analog(&tm);
		return;
	}
	if (which == WORDS) {
		draw_words(&tm);
		return;
	}
	strftime(s, sizeof(s), "%H:%M", &tm);
	centred(&big, W / 2, which == NIGHT ? 340 : 310, s, colour);
	if (which == NIGHT)
		return;
	strftime(s, sizeof(s), "%A, %e %B %Y", &tm);
	centred(&mid, W / 2, 398, s, GREY);
	box(100, 438, 10 * tm.tm_sec + 10, 5, 2, ACCENT);	/* seconds */
}

/* Small pictures of all faces, made with the big ones. */
static void draw_thumbs(void)
{
	for (int f = 0; f < N_FACES; f++) {
		memset(back, 0, sizeof(back));
		draw_face(f);
		for (int j = 0; j < THUMB_H; j++)
			for (int i = 0; i < THUMB_W; i++) {
				int x0 = i * W / THUMB_W, x1 = (i + 1) * W / THUMB_W;
				int y0 = j * H / THUMB_H, y1 = (j + 1) * H / THUMB_H;
				int r = 0, g = 0, b = 0, n = (x1 - x0) * (y1 - y0);

				for (int x = x0; x < x1; x++)
					for (int y = y0; y < y1; y++) {
						uint32_t p = back[W - 1 - x][y];

						r += p >> 16 & 255;
						g += p >> 8 & 255;
						b += p & 255;
					}
				thumb[f][j][i] = r / n << 16 | g / n << 8 | b / n;
			}
	}
	memset(back, 0, sizeof(back));
}

static void draw_faces(void)
{
	for (int f = 0; f < N_FACES; f++) {
		int x = f % 2 ? 420 : 100, y = f / 2 ? 214 : 12;

		box(x - 4, y - 4, THUMB_W + 8, THUMB_H + 8, 12, f == face ? ACCENT : CARD);
		for (int j = 0; j < THUMB_H; j++)
			for (int i = 0; i < THUMB_W; i++)
				put(x + i, y + j, thumb[f][j][i], 255);
		centred(&small, x + THUMB_W / 2, y + THUMB_H + 24, face_name[f], f == face ? WHITE : GREY);
	}
}

static void menu_icon(uint32_t c)
{
	for (int i = 0; i < 3; i++)
		box(34, 36 + i * 13, 42, 5, 2, c);
}
static struct button buttons[48];	/* of the current screen */
static int n_buttons;
static const struct button *held;	/* the button the finger went down on */
static int over;			/* and whether it is still on it */

static void button(int x, int y, int w, int h, const char *label, int act)
{
	int red = act == DO_RESTART || act == ERASE_ANDROID;
	int blue = act == CONNECT || act == INSTALL || act == CONTINUE || act == BT_YES;
	struct button *b = &buttons[n_buttons++];

	*b = (struct button){ x, y, w, h, "", act, red ? RED : blue ? 0x2f6fc4 : CARD,
			      red ? RED_PRESSED : blue ? ACCENT : PRESSED };
	snprintf(b->label, sizeof(b->label), "%s", label);
}

/* The menu is longer than the screen: slide to see the rest. */
static const struct { const char *label; int act; } menu_items[] = {
	{ "Clock face", GO_FACES }, { "Settings", GO_LIGHTS }, { "Wi-Fi", GO_WIFI }, { "Bluetooth", GO_BLUETOOTH },
	{ "Desktop", GO_DESKTOP }, { "Info", GO_INFO }, { "Console", GO_CONSOLE }, { "Restart", GO_RESTART } };
#define MENU_ITEMS ((int)(sizeof(menu_items) / sizeof(menu_items[0])))
#define MENU_STEP 78
#define MENU_END (16 + MENU_ITEMS * MENU_STEP - H)	/* the last position */
static int menu_at;			/* how far it has been slid */

static const char *const keys[4][3] = {
	{ "qwertyuiop", "asdfghjkl", "zxcvbnm" },
	{ "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM" },
	{ "1234567890", "@#$%&-+()", "*\"':;!?" },
	{ "[]{}<>^~|`", "\\/_=.,-+*", "!?@#$%&" },
};

static void layout(void)
{
	n_buttons = 0;
	switch (now) {
	case HOME:
		button(0, 0, 130, 110, "", GO_MENU);
		if (song.playing)
			button(590, 0, 110, 110, "", GO_SONG);
		break;
	case MENU:
		for (int i = 0; i < MENU_ITEMS; i++)
			button(12, 12 + i * MENU_STEP - menu_at, 292, MENU_STEP - 8, menu_items[i].label, menu_items[i].act);
		button(340, 0, 460, 480, "", GO_HOME);	/* beside it: close */
		break;
	case DESKTOP:
		for (int i = 0; desk_state == CHOOSING && i < n_desks; i++)
			button(40, 68 + i * 60, 720, 54, "", OPEN_DESKTOP + i);
		if (desk_state != ADDING)
			button(300, 404, 200, 66, "Back", GO_HOME);
		break;
	case SONG:
		button(0, 0, 200, 110, "", GO_HOME);
		button(235, 384, 100, 80, " ", PREVIOUS);
		button(350, 384, 100, 80, " ", PLAY);
		button(465, 384, 100, 80, " ", NEXT);
		break;
	case BLUETOOTH:
		if (bt_code[0]) {
			button(90, 350, 290, 96, "No", BT_NO);
			button(420, 350, 290, 96, "Yes", BT_YES);
			break;
		}
		button(60, 376, 210, 80, "Back", GO_HOME);
		if (!bt_busy && !bt_pairing)
			button(295, 376, 210, 80, bt_on ? "Turn off" : "Turn on", BT_SWITCH);
		if (!bt_busy && bt_on && !bt_pairing)
			button(530, 376, 210, 80, "Pair phone", BT_PAIR);
		if (bt_pairing)
			button(295, 376, 210, 80, "Stop", BT_NO);
		break;
	case FACES:
		for (int i = 0; i < N_FACES; i++)
			button(i % 2 ? 420 : 100, i / 2 ? 214 : 12, THUMB_W, THUMB_H + 34, "", SET_FACE + i);
		button(300, 416, 200, 56, "Back", GO_HOME);
		break;
	case LIGHTS:
		button(60, 74, 680, 100, "", SLIDER);
		button(60, 230, 680, 100, "", VOLUME);
		button(290, 368, 220, 84, "Back", GO_HOME);
		break;
	case WIFI:
		for (int i = 0; i < ROWS && page * ROWS + i < n_nets; i++)
			button(40, 76 + i * 72, 720, 64, "", PICK + page * ROWS + i);
		button(60, 376, 210, 76, "Back", GO_HOME);
		button(295, 376, 210, 76, "Search", RESCAN);
		if (n_nets > ROWS)
			button(530, 376, 210, 76, "More", NEXT_PAGE);
		break;
	case KEYS:
		button(650, 52, 110, 58, reveal ? "Hide" : "Show", SHOW);
		for (int r = 0; r < 3; r++) {
			const char *k = keys[layer][r];
			int n = strlen(k), x = r == 0 ? 11 : r == 1 ? 50 : 128;

			for (int i = 0; i < n; i++)
				button(x + i * 78, 126 + r * 74, 70, 66, (char[]){ k[i], 0 },
				       KEY + (unsigned char)k[i]);
		}
		button(11, 274, 109, 66, layer == LOWER ? "ABC" : layer == UPPER ? "abc" :
		       layer == DIGITS ? "[]{}" : "123", SHIFT);
		button(674, 274, 115, 66, "Delete", ERASE);
		button(24, 348, 110, 74, layer < DIGITS ? "123" : "abc", LAYER);
		button(142, 348, 220, 74, "Space", KEY + ' ');
		button(370, 348, 70, 74, ".", KEY + '.');
		button(448, 348, 150, 74, "Cancel", GO_WIFI);
		button(606, 348, 170, 74, "Connect", CONNECT);
		break;
	case JOIN:
		if (result < 0) {
			button(90, 320, 290, 100, "Back", GO_WIFI);
			button(420, 320, 290, 100, "Try again", RETRY);
		} else {
			button(255, 320, 290, 100, result ? "Done" : "Cancel", result ? GO_HOME : GO_WIFI);
		}
		break;
	case INFO:
		if (can_install()) {
			button(50, 376, 220, 80, "Back", GO_HOME);
			button(290, 376, 220, 80, "Update", GO_UPDATE);
			button(530, 376, 220, 80, "Install", GO_SETUP);
		} else {
			button(170, 376, 220, 80, "Back", GO_HOME);
			button(410, 376, 220, 80, "Update", GO_UPDATE);
		}
		break;
	case SETUP:
		if (setup == EXPLAIN) {
			button(90, 350, 290, 96, "Cancel", GO_INFO);
			button(420, 350, 290, 96, "Continue", CONTINUE);
		} else if (setup == SURE) {	/* swapped, so that a double tap cancels */
			button(90, 350, 290, 96, "Erase", ERASE_ANDROID);
			button(420, 350, 290, 96, "Cancel", GO_INFO);
		} else if (setup == SET_UP) {
			button(255, 350, 290, 96, "Restart", DO_RESTART);
		} else if (setup == SETUP_FAILED) {
			button(90, 350, 290, 96, "Back", GO_INFO);
			button(420, 350, 290, 96, "Try again", CONTINUE);
		}
		break;
	case UPDATE:
		if (update == INSTALLING)
			break;			/* no way back: the kernel is replaced */
		if (update == AVAILABLE) {
			button(90, 320, 290, 100, "Not now", GO_INFO);
			button(420, 320, 290, 100, "Install", INSTALL);
		} else {
			button(255, 320, 290, 100, "Back", GO_INFO);
		}
		break;
	case RESTART:
		button(90, 300, 290, 110, "Cancel", GO_HOME);
		button(420, 300, 290, 110, "Restart", DO_RESTART);
		break;
	case CONSOLE:
		break;
	}
}

/* A finger is wider than the gaps between keys, so take the nearest button. */
static const struct button *hit(int x, int y)
{
	const struct button *best = NULL;
	int least = now == KEYS ? 9 : 1;

	for (const struct button *b = buttons; b < buttons + n_buttons; b++) {
		int dx = x < b->x ? b->x - x : x >= b->x + b->w ? x - b->x - b->w + 1 : 0;
		int dy = y < b->y ? b->y - y : y >= b->y + b->h ? y - b->y - b->h + 1 : 0;
		int d = dx > dy ? dx : dy;

		if (d < least) {
			least = d;
			best = b;
		}
	}
	return best;
}

static void draw_wifi(void)
{
	char s[64];

	centred(&mid, W / 2, 54, "Wi-Fi", WHITE);
	if (job.fd >= 0)
		text(&small, 610, 52, "Searching...", GREY);
	if (!n_nets)
		centred(&small, W / 2, 220, !scanned ? "Looking for networks" :
			scanned < 0 ? "Wi-Fi is not ready yet" : "No networks found", GREY);
	for (int i = 0; i < ROWS && page * ROWS + i < n_nets; i++) {
		const struct net *n = &nets[page * ROWS + i];
		int y = 76 + i * 72, on = !strcmp(n->ssid, joined);
		int down = held && over && held->act == PICK + page * ROWS + i;

		box(40, y, 720, 64, 18, down ? PRESSED : CARD);

		fan(88, y + 48, bars(n->signal), on ? ACCENT : WHITE);
		text(&small, 136, y + 41, fit(&small, n->ssid, 380), WHITE);
		snprintf(s, sizeof(s), "%s", on ? "Connected" : n->locked ? "Password" : "Open");
		text(&small, 736 - width(&small, s), y + 41, s, on ? ACCENT : GREY);
	}
}

static void draw_keys(void)
{
	char s[80];
	int n = strlen(password);

	snprintf(s, sizeof(s), "Password for %s", fit(&small, chosen.ssid, 380));
	text(&small, 40, 38, s, GREY);
	box(40, 52, 600, 58, 14, CARD);
	if (reveal)
		snprintf(s, sizeof(s), "%s", password);
	else
		memset(s, '*', n), s[n] = 0;
	/* Keep the end in view. */
	n = 0;
	while (width(&small, s + n) > 560)
		n++;
	text(&small, 58, 90, s + n, WHITE);
	box(60 + width(&small, s + n), 66, 3, 30, 1, ACCENT);
	wipe(s, sizeof(s));
}

static void draw_join(void)
{
	char s[80];

	snprintf(s, sizeof(s), result > 0 ? "Connected to %s" : result ? "Could not connect to %s" :
		 "Connecting to %s", fit(&mid, chosen.ssid, 460));
	centred(width(&mid, s) > 740 ? &small : &mid, W / 2, 130, s, WHITE);
	if (result) {
		centred(&small, W / 2, 190, message[0], GREY);
		centred(&small, W / 2, 228, message[1], GREY);
	} else {
		snprintf(s, sizeof(s), "%.*s", (int)(time(NULL) % 4), "...");
		text(&mid, W / 2 - 15, 200, s, GREY);
	}
}

static void line(int n, const char *name, const char *fmt, ...)
{
	char s[96];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(s, sizeof(s), fmt, ap);
	va_end(ap);
	text(&small, 90, 98 + n * 40, name, GREY);
	text(&small, 290, 98 + n * 40, s, WHITE);
}

static void draw_info(void)
{
	char s[128], usb[64] = "not connected", wifi[64] = "not connected";
	struct utsname u;
	struct sysinfo si;
	long total = 0, avail = 0, up;
	int dbm;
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

	dbm = link_signal();
	if (dbm)
		snprintf(wifi, sizeof(wifi), "connected, %d dBm", dbm);

	centred(&mid, W / 2, 52, "System", WHITE);
	line(0, "System", "build %d, Linux %s", build, u.release);
	line(1, "Processor", "%ld of 4 cores, load %.2f",
	     sysconf(_SC_NPROCESSORS_ONLN), si.loads[0] / 65536.0);
	line(2, "Memory", "%ld of %ld MB free", avail / 1024, total / 1024);
	line(3, "Running for", "%ld h %02ld min %02ld s", up / 3600, up / 60 % 60, up % 60);
	line(4, "USB", "%s", usb);
	line(5, "Wi-Fi", "%s", wifi);
	line(6, "Brightness", light_max > 0 ? "%d%%" : "%d%% (picture only)", level);
}

static void draw_update(void)
{
	char s[80];

	centred(&mid, W / 2, 110, update == AVAILABLE ? "An update is available" :
		update == NEWEST ? "The clock is up to date" : update == INSTALLING ? "Updating" :
		update == CHECKING ? "Looking for updates" : "The update did not work", WHITE);
	if (update == AVAILABLE) {
		snprintf(s, sizeof(s), "Build %d is ready. This is build %d.", next_build, build);
		centred(&small, W / 2, 170, s, GREY);
		centred(&small, W / 2, 208, "The clock starts again and keeps its Wi-Fi login.", GREY);
		centred(&small, W / 2, 246, installed() ? "Your files and programs stay." :
			"Programs that you installed are lost.", GREY);
	} else if (update == NEWEST) {
		snprintf(s, sizeof(s), "This is build %d.", build);
		centred(&small, W / 2, 170, s, GREY);
	} else {
		centred(&small, W / 2, 180, update_text, GREY);
	}
	if (update == INSTALLING)
		centred(&small, W / 2, 330, "Please leave the clock on.", GREY);
}

/* A triangle pointing right (way 1) or left (-1); x, y: its middle. */
static void triangle(int x, int y, int size, int way, uint32_t c)
{
	for (int i = -size; i <= size; i++) {
		int half = (size - i) * 11 / 20;	/* i: towards the point */

		for (int j = -half; j <= half; j++)
			put(x + way * i, y + j, c, abs(j) == half ? 150 : 255);
	}
}

static void draw_song(void)
{
	int at = song.position + (song.playing && song.read ? time(NULL) - song.read : 0);
	const char *name = song.title[0] ? song.title : "Music";
	char s[200];
	time_t t = time(NULL);

	if (song.length && at > song.length)
		at = song.length;
	strftime(s, sizeof(s), "%H:%M", localtime(&t));
	text(&mid, 34, 62, s, GREY);
	snprintf(s, sizeof(s), "%s%s%s", song.app, song.app[0] && song.device[0] ? " - " : "", song.device);
	text(&small, 766 - width(&small, fit(&small, s, 540)), 58, fit(&small, s, 540), ACCENT);
	if (width(&title, name) <= 720)
		centred(&title, W / 2, 180, name, WHITE);
	else
		centred(&mid, W / 2, 176, fit(&mid, name, 720), WHITE);
	centred(&mid, W / 2, 238, fit(&mid, song.artist, 720), 0xc8ccd2);
	centred(&small, W / 2, 282, fit(&small, song.album, 720), GREY);
	if (song.length) {
		box(110, 322, 580, 8, 4, CARD);
		box(110, 322, 8 + 572 * at / song.length, 8, 4, ACCENT);
		snprintf(s, sizeof(s), "%d:%02d", at / 60, at % 60);
		text(&small, 110, 362, s, GREY);
		snprintf(s, sizeof(s), "%d:%02d", song.length / 60, song.length % 60);
		text(&small, 690 - width(&small, s), 362, s, GREY);
	}
}

/* The pictures on the song's buttons, drawn over them. */
static void draw_song_buttons(void)
{
	triangle(285, 424, 16, -1, WHITE);
	box(264, 407, 6, 34, 2, WHITE);
	if (song.playing) {
		box(385, 404, 10, 40, 3, WHITE);
		box(405, 404, 10, 40, 3, WHITE);
	} else {
		triangle(402, 424, 20, 1, WHITE);
	}
	triangle(515, 424, 16, 1, WHITE);
	box(530, 407, 6, 34, 2, WHITE);
}

static void draw_desktop(void)
{
	centred(&mid, W / 2, 48, "Desktop", WHITE);
	if (desk_state == ADDING) {
		centred(&small, W / 2, 170, fit(&small, desk_text, 720), WHITE);
		centred(&small, W / 2, 230, "This can take 10 minutes. Please leave the clock on.", GREY);
		return;
	}
	if (desk_state == LISTING)
		return;
	for (int i = 0; i < n_desks; i++) {
		const char *s = desks[i].there ? "Open" : "Install";
		const struct button *b = &buttons[i];

		box(b->x, b->y, b->w, b->h, 16, b == held && over ? PRESSED : CARD);
		text(&small, b->x + 24, b->y + 36, fit(&small, desks[i].name, 500), WHITE);
		text(&small, b->x + b->w - 24 - width(&small, s), b->y + 36, s, desks[i].there ? ACCENT : GREY);
	}
	if (desk_text[0])
		centred(&small, W / 2, 392, fit(&small, desk_text, 760), GREY);
}

static void draw_bluetooth(void)
{
	char s[200];

	if (bt_code[0]) {
		int plain = !strcmp(bt_code, "none");

		centred(&mid, W / 2, 80, plain ? "A phone wants to pair" : "Is this the code on your phone?", WHITE);
		if (!plain)
			centred(&title, W / 2, 200, bt_code, ACCENT);
		centred(&small, W / 2, 280, plain ? "Allow it only if this is your phone." :
			"If it is another code, or not your phone, choose No.", GREY);
		return;
	}
	centred(&mid, W / 2, 80, "Bluetooth", WHITE);
	if (bt_busy) {
		centred(&small, W / 2, 170, bt_on ? "Turning off..." : "Turning on...", GREY);
		if (!strncmp(bt_message, "Getting", 7))
			centred(&small, W / 2, 310, bt_message, GREY);
	} else if (!bt_on) {
		centred(&small, W / 2, 170, "It is off. Turn it on to use the clock as a", GREY);
		centred(&small, W / 2, 206, "speaker for your phone.", GREY);
	} else if (bt_pairing) {
		centred(&small, W / 2, 170, "In your phone's Bluetooth settings, choose", GREY);
		centred(&mid, W / 2, 230, "Mi Smart Clock", ACCENT);
		centred(&small, W / 2, 286, "It is visible for 3 minutes.", GREY);
	} else if (song.device[0]) {
		snprintf(s, sizeof(s), "Connected to %s", song.device);
		centred(&small, W / 2, 170, fit(&small, s, 720), WHITE);
		centred(&small, W / 2, 210, "Play music on it, and it comes out here.", GREY);
	} else {
		centred(&small, W / 2, 170, "It is on. No phone is connected.", GREY);
		centred(&small, W / 2, 206, "Choose \"Mi Smart Clock\" on a phone you have paired.", GREY);
	}
	if (!bt_busy && !bt_pairing)
		centred(&small, W / 2, 310, fit(&small, bt_message, 720), GREY);
}

static void draw_setup(void)
{
	static const char *const title[] = {
		"Install Linux on this clock", "Erase Android for good?", "Installing",
		"Linux is installed", "The installation did not work" };

	centred(&mid, W / 2, 90, title[setup], WHITE);
	if (setup == EXPLAIN) {
		centred(&small, W / 2, 150, "Linux will start by itself, without a computer, and", GREY);
		centred(&small, W / 2, 186, "keep its files, programs and Wi-Fi login.", GREY);
		centred(&small, W / 2, 240, "It takes the place of Android. Android and", WHITE);
		centred(&small, W / 2, 276, "everything saved in it are erased.", WHITE);
	} else if (setup == SURE) {
		centred(&small, W / 2, 160, "Android's system, apps, accounts and settings", GREY);
		centred(&small, W / 2, 196, "are erased. Only a backup can bring them back.", GREY);
	} else if (setup == SET_UP) {
		centred(&small, W / 2, 170, "Restart to use it.", GREY);
	} else {
		centred(&small, W / 2, 180, setup_text, GREY);
		if (setup == SETTING_UP)
			centred(&small, W / 2, 330, "Please leave the clock on.", GREY);
	}
}

static void volume_text(char *to, int size)
{
	if (volume)
		snprintf(to, size, "Volume %d of %d", volume, LOUDEST);
	else
		snprintf(to, size, "Sound is off");
}

static void slider(int y, int value, int most)
{
	int x = TRACK_X + TRACK_W * value / most;

	box(TRACK_X, y - 12, TRACK_W, 24, 12, CARD);
	if (value)
		box(TRACK_X, y - 12, x - TRACK_X < 24 ? 24 : x - TRACK_X, 24, 12, ACCENT);
	box(x - 30, y - 30, 60, 60, 30, WHITE);
}

/* Over any screen, for a moment after a volume button. */
static void draw_volume(void)
{
	char s[32];

	volume_text(s, sizeof(s));
	box(190, 24, 420, 104, 26, PRESSED);
	centred(&small, W / 2, 68, s, WHITE);
	box(220, 88, 360, 14, 7, CARD);
	if (volume)
		box(220, 88, 360 * volume / LOUDEST, 14, 7, ACCENT);
}

static void draw_menu(void)
{
	box(-24, 0, 350, H, 24, 0x14161a);
	box(312, 14, 5, H - 28, 2, CARD);		/* the scroll bar */
	box(312, 14 + (H - 28) * menu_at / (MENU_END + H), 5, (H - 28) * H / (MENU_END + H), 2, GREY);
}

static void draw(int all)
{
	char s[64];
	int dbm;

	if (now == CONSOLE || (now == DESKTOP && desk_state == RUNNING))
		return;
	if (now == MENU && time(NULL) > menu_until)
		now = HOME;
	bt_read();
	if (song.playing)
		quiet_since = time(NULL);
	else if (song_seen && time(NULL) > quiet_since + 60)
		song_seen = 0;
	/* Music opens its screen by itself, once; it closes a minute after the music. */
	if (now == HOME && song.playing && !song_seen) {
		song_seen = 1;
		now = SONG;
	}
	if (now == SONG && (!song_seen || !song.device[0]))
		now = HOME;
	layout();
	if (now == FACES)
		draw_thumbs();
	memset(back, 0, sizeof(back));

	switch (now) {
	case HOME:
	case MENU: {
		static uint32_t behind[W][H];	/* the menu's background, for a second */
		static time_t made;

		if (now == MENU && made == time(NULL)) {
			memcpy(back, behind, sizeof(back));
			draw_menu();
			break;
		}
		draw_face(face);
		if (rescue())
			centred(&small, W / 2, 471, "Rescue system. Restart for the usual one.", GREY);
		dbm = link_signal();
		if (dbm && face != NIGHT)
			fan(738, 62, bars(dbm), GREY);
		if (now == HOME) {
			menu_icon(face == NIGHT ? 0x4a100a : GREY);
			if (song.playing)
				triangle(660, 50, 15, 1, face == NIGHT ? 0x4a100a : ACCENT);
			break;
		}
		for (int i = 0; i < W; i++)	/* the face goes into the background */
			for (int j = 0; j < H; j++)
				back[i][j] = back[i][j] >> 2 & 0x3f3f3f;
		memcpy(behind, back, sizeof(back));
		made = time(NULL);
		draw_menu();
		break;
	}
	case FACES:
		draw_faces();
		break;
	case SONG:
		draw_song();
		break;
	case BLUETOOTH:
		draw_bluetooth();
		break;
	case DESKTOP:
		draw_desktop();
		break;
	case LIGHTS: {
		snprintf(s, sizeof(s), "Brightness %d%%", level);
		centred(&mid, W / 2, 66, s, WHITE);
		slider(124, level, 100);
		volume_text(s, sizeof(s));
		centred(&mid, W / 2, 222, s, WHITE);
		slider(280, volume, LOUDEST);
		break;
	}
	case WIFI:
		draw_wifi();
		break;
	case KEYS:
		draw_keys();
		break;
	case JOIN:
		draw_join();
		break;
	case INFO:
		draw_info();
		break;
	case UPDATE:
		draw_update();
		break;
	case SETUP:
		draw_setup();
		break;
	case RESTART:
		centred(&mid, W / 2, 130, "Restart the clock?", WHITE);
		if (installed())
			break;
		centred(&small, W / 2, 190, "Linux runs from memory, so files", GREY);
		centred(&small, W / 2, 228, "saved in it are lost.", GREY);
		break;
	default:
		break;
	}

	for (const struct button *b = buttons; b < buttons + n_buttons; b++)
		if (b->label[0]) {
			box(b->x, b->y, b->w, b->h, now == KEYS ? 14 : 22, b == held && over ? b->down : b->col);
			if (now == MENU)
				text(&small, b->x + 28, b->y + b->h / 2 + 9, b->label, WHITE);
			else
				centred(&small, b->x + b->w / 2, b->y + b->h / 2 + 9, b->label, WHITE);
		}
	if (now == SONG)
		draw_song_buttons();
	/* An update: a dot on the menu icon, then on Info, then on Update */
	if (((now == HOME && face != NIGHT) || now == INFO) && update_waiting())
		box(now == HOME ? 82 : can_install() ? 482 : 602, now == HOME ? 30 : 386, 14, 14, 7, ACCENT);
	for (int i = 0; now == MENU && i < MENU_ITEMS; i++)
		if (menu_items[i].act == GO_INFO && update_waiting())
			box(272, 12 + i * MENU_STEP - menu_at + 28, 14, 14, 7, ACCENT);
	if (time(NULL) < volume_until && now != LIGHTS)
		draw_volume();
	if (dark && light_max <= 0)	/* no light to turn off */
		memset(back, 0, sizeof(back));
	flush(all);
}

static void text_mode(int on)
{
	if (tty >= 0)
		ioctl(tty, KDSETMODE, on ? KD_TEXT : KD_GRAPHICS);
}

static void search(void)
{
	job_start("/wifi-scan", NULL, NULL, NULL);
}

static void connect_to(void)
{
	job_stop();
	now = JOIN;
	result = 0;
	message[0][0] = message[1][0] = 0;
	if (job_start("/wifi-connect", NULL, chosen.ssid, password)) {
		result = -1;
		strcpy(message[0], "could not start the connection");
	}
}

static void job_done(void)
{
	if (now == JOIN && !result) {
		int n = 0;

		result = job.code ? -1 : 1;
		for (char *l = strtok(job.out, "\n"); l && n < 2; l = strtok(NULL, "\n"))
			if (strncmp(l, "joined", 6))
				snprintf(message[n++], sizeof(message[0]), "%s", l);
		if (result > 0)
			wipe(password, sizeof(password));
	} else if (now == UPDATE) {
		last_line(update_text, sizeof(update_text));
		if (update == CHECKING && !job.code && sscanf(update_text, "new %d", &next_build) == 1)
			update = AVAILABLE;
		else if (update == CHECKING && !job.code)
			update = NEWEST;
		else
			update = UPDATE_FAILED;
	} else if (now == DESKTOP && desk_state == LISTING) {
		n_desks = 0;
		for (char *l = strtok(job.out, "\n"); l && n_desks < DESKTOPS; l = strtok(NULL, "\n")) {
			char there[16];

			if (sscanf(l, "%31[^|]|%15[^|]|%39[^\n]", desks[n_desks].id, there, desks[n_desks].name) == 3)
				desks[n_desks++].there = !strcmp(there, "installed");
		}
		desk_state = CHOOSING;
	} else if (now == DESKTOP && desk_state == ADDING) {
		last_line(desk_text, sizeof(desk_text));
		desk_state = LISTING;
		job_start("/clock-desktop", "list", NULL, NULL);
	} else if (now == DESKTOP && desk_state == RUNNING) {
		last_line(desk_text, sizeof(desk_text));
		desk_state = CHOOSING;
		if (!job.code)			/* somebody chose "Back to the clock" */
			now = HOME;
		text_mode(0);
		draw(1);
	} else if (now == SETUP && setup == SETTING_UP) {
		last_line(setup_text, sizeof(setup_text));
		setup = job.code ? SETUP_FAILED : SET_UP;
	} else if (now == WIFI) {
		scanned = job.code ? -1 : 1;
		if (!job.code)
			parse_scan(job.out);
		if (page * ROWS >= n_nets)
			page = 0;
	}
}

static void act(int a)
{
	int n = strlen(password);

	if (a >= KEY) {
		if (n < (int)sizeof(password) - 1) {
			password[n] = a - KEY;
			password[n + 1] = 0;
		}
		if (layer == UPPER)
			layer = LOWER;
		return;
	}
	if (a >= PICK) {
		if (a - PICK >= n_nets)
			return;
		chosen = nets[a - PICK];
		wipe(password, sizeof(password));
		layer = LOWER;
		reveal = 0;
		if (!strcmp(chosen.ssid, joined))
			return;
		if (chosen.locked) {
			job_stop();
			now = KEYS;
		} else {
			connect_to();
		}
		return;
	}
	if (a >= OPEN_DESKTOP && a < SET_FACE) {
		desk = a - OPEN_DESKTOP;
		if (desk >= n_desks)
			return;
		snprintf(desk_text, sizeof(desk_text), desks[desk].there ? "Starting %s..." : "Getting %s...", desks[desk].name);
		draw(0);
		job_what = desks[desk].id;
		if (!job_start("/clock-desktop", desks[desk].there ? "run" : "install", NULL, NULL))
			desk_state = desks[desk].there ? RUNNING : ADDING;
		return;
	}
	if (a >= SET_FACE) {
		face_set(a - SET_FACE);
		now = HOME;
		return;
	}
	switch (a) {
	case GO_MENU:
		menu_until = time(NULL) + 20;
		menu_at = 0;
		now = MENU;
		break;
	case GO_FACES: now = FACES; break;
	case GO_SONG: now = SONG; break;
	case GO_DESKTOP:
		job_stop();
		now = DESKTOP;
		desk_state = LISTING;
		desk_text[0] = 0;
		job_start("/clock-desktop", "list", NULL, NULL);
		break;
	case GO_BLUETOOTH:
		unlink("/run/bluetooth.message");
		now = BLUETOOTH;
		break;
	case BT_SWITCH:
		bt_busy = 1;
		bt_since = time(NULL);
		unlink("/run/bluetooth.failed");
		run(bt_on ? "/clock-bluetooth off > /run/bluetooth.message 2>&1" :
			    "/clock-bluetooth on > /run/bluetooth.message 2>&1 || : > /run/bluetooth.failed");
		break;
	case BT_PAIR: run("/clock-bluetooth pair > /run/bluetooth.message 2>&1"); break;
	case BT_YES: run("echo yes > " BT "answer; rm -f " BT "code"); break;
	case BT_NO: run("echo no > " BT "answer; rm -f " BT "code"); break;
	case PREVIOUS: run("bluetoothctl player.previous"); break;
	case NEXT: run("bluetoothctl player.next"); break;
	case PLAY: run(song.playing ? "bluetoothctl player.pause" : "bluetoothctl player.play"); break;
	case GO_HOME:
		job_stop();
		now = HOME;
		break;
	case GO_LIGHTS:
		volume_read();
		now = LIGHTS;
		break;
	case GO_WIFI:
		job_stop();
		wipe(password, sizeof(password));
		now = WIFI;
		page = 0;
		search();
		break;
	case RESCAN: search(); break;
	case NEXT_PAGE: page = (page + 1) * ROWS < n_nets ? page + 1 : 0; break;
	case SHOW: reveal = !reveal; break;
	case SHIFT: layer = layer == LOWER ? UPPER : layer == UPPER ? LOWER :
			    layer == DIGITS ? SYMBOLS : DIGITS; break;
	case LAYER: layer = layer < DIGITS ? DIGITS : LOWER; break;
	case ERASE: if (n) password[n - 1] = 0; break;
	case CONNECT: connect_to(); break;
	case RETRY: if (chosen.locked) now = KEYS; else connect_to(); break;
	case GO_INFO:
		job_stop();
		now = INFO;
		break;
	case GO_UPDATE:
		job_stop();
		now = UPDATE;
		update = CHECKING;
		update_text[0] = 0;
		job_start("/clock-update", "check", NULL, NULL);
		break;
	case INSTALL:
		if (!job_start("/clock-update", "install", NULL, NULL))
			update = INSTALLING;
		update_text[0] = 0;
		break;
	case GO_SETUP:
		now = SETUP;
		setup = EXPLAIN;
		break;
	case CONTINUE: setup = SURE; break;
	case ERASE_ANDROID:
		setup_text[0] = 0;
		setup = job_start("/clock-disk", "install", NULL, NULL) ? SETUP_FAILED : SETTING_UP;
		break;
	case GO_RESTART: now = RESTART; break;
	case GO_CONSOLE: now = CONSOLE; text_mode(1); break;
	case DO_RESTART: sync(); reboot(RB_AUTOBOOT); break;
	default: break;
	}
}

/* what: 1 down, 0 moved, -1 up */
static void finger(int what, int x, int y)
{
	static int leaving, waking, from_x, from_y, from_at, sliding;

	if (dark && what == 1) {	/* this touch only turns the screen on */
		waking = 1;
		screen_on(1);
		draw(1);
	}
	if (waking) {
		waking = what != -1;
		return;
	}
	if (now == DESKTOP && desk_state == RUNNING)
		return;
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
	if (what == 1) {
		held = hit(x, y);
		from_x = x;
		from_y = y;
		from_at = menu_at;
		sliding = 0;
	}
	if (now == MENU && from_x < 330 && (sliding || abs(y - from_y) > 14)) {
		sliding = 1;			/* the menu follows the finger; nothing is chosen */
		held = NULL;
		menu_at = from_at + from_y - y;
		menu_at = menu_at < 0 ? 0 : menu_at > MENU_END ? MENU_END : menu_at;
		menu_until = time(NULL) + 20;
		draw(0);
		return;
	}
	if (now == HOME && what == -1 && abs(x - from_x) > 120 && abs(y - from_y) < 120) {
		held = NULL;		/* a swipe: the next face, or the one before */
		face_set(face + (x < from_x ? 1 : -1));
	}
	over = held && hit(x, y) == held;
	if (held && held->act == SLIDER) {
		if (what >= 0)
			light_set((x - TRACK_X) * 100 / TRACK_W);
		else
			light_save();
	} else if (held && held->act == VOLUME) {
		if (what >= 0)
			volume_set(((x - TRACK_X) * LOUDEST + TRACK_W / 2) / TRACK_W);
	} else if (what == -1 && over) {
		int a = held->act;

		held = NULL;
		act(a);
	}
	if (what == -1)
		held = NULL;
	draw(0);
}

static void quit(int sig)
{
	screen_on(1);
	text_mode(1);
	_exit(sig ? 128 + sig : 0);
}

static void key(int code)
{
	if (code == KEY_POWER) {
		screen_on(dark);
		draw(1);
		return;
	}
	if (code != KEY_VOLUMEUP && code != KEY_VOLUMEDOWN)
		return;
	volume_read();			/* it may have been set elsewhere */
	volume_set(volume + (code == KEY_VOLUMEUP ? 1 : -1));
	volume_until = time(NULL) + 3;
	draw(0);
}

/* The other input devices: volume + is on the chip, volume - on the power chip. */
#define KEY_DEVICES 4
static int key_fd[KEY_DEVICES] = { -1, -1, -1, -1 };

static void keys_open(const char *touch)
{
	char path[32];

	for (int i = 0; i < KEY_DEVICES; i++) {
		snprintf(path, sizeof(path), "/dev/input/event%d", i);
		if (key_fd[i] < 0 && strcmp(path, touch))
			key_fd[i] = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	}
}

static void keys_read(int i)
{
	struct input_event e;
	int n;

	while ((n = read(key_fd[i], &e, sizeof(e))) == sizeof(e))
		if (e.type == EV_KEY && e.value == 1)
			key(e.code);
	if (!n || (n < 0 && errno != EAGAIN && errno != EINTR)) {
		close(key_fd[i]);
		key_fd[i] = -1;
	}
}

int main(int argc, char **argv)
{
	const char *input = argc > 1 ? argv[1] : "/dev/input/event0";
	struct fb_var_screeninfo v;
	struct fb_fix_screeninfo fix;
	int in = -1, fd, x = 0, y = 0, down = 0, was = 0, moves;
	char s[32];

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
	signal(SIGPIPE, SIG_IGN);
	light_init();
	screen_on(1);
	face_read();
	volume_read();
	if (read_line("/version", s, sizeof(s)))
		build = atoi(s);
	text_mode(0);
	draw(1);

	for (;;) {
		struct input_event e[32];
		struct pollfd p[2 + KEY_DEVICES];
		struct timespec ts;
		int n;

		if (in < 0)
			in = open(input, O_RDWR | O_NONBLOCK | O_CLOEXEC);
		clock_gettime(CLOCK_REALTIME, &ts);
		p[0] = (struct pollfd){ .fd = in, .events = POLLIN };
		/* Leave results for later while a finger is down: the buttons would move. */
		p[1] = (struct pollfd){ .fd = held ? -1 : job.fd, .events = POLLIN };
		keys_open(input);
		for (int i = 0; i < KEY_DEVICES; i++)
			p[2 + i] = (struct pollfd){ .fd = key_fd[i], .events = POLLIN };
		n = poll(p, 2 + KEY_DEVICES, 1001 - ts.tv_nsec / 1000000);	/* to the next second */
		for (int i = 0; n > 0 && i < KEY_DEVICES; i++)
			if (p[2 + i].revents)
				keys_read(i);
		if (n > 0 && p[1].revents) {
			int done = job_read();

			if (done)
				job_done();
			else if (now == UPDATE && update == INSTALLING)
				last_line(update_text, sizeof(update_text));
			else if (now == SETUP && setup == SETTING_UP)
				last_line(setup_text, sizeof(setup_text));
			else if (now == DESKTOP && desk_state == ADDING)
				last_line(desk_text, sizeof(desk_text));
			if (done || now == UPDATE || now == SETUP || now == DESKTOP)
				draw(0);
		}
		if (n <= 0) {
			/* The chip needs some seconds after the start: ask again. */
			if (now == WIFI && scanned <= 0 && job.fd < 0 && !held && ts.tv_sec % 3 == 0)
				search();
			if (!held)
				draw(0);
			continue;
		}
		if (!p[0].revents)
			continue;
		n = read(in, e, sizeof(e));
		if (n < 0 && (errno == EAGAIN || errno == EINTR))
			continue;
		if (n <= 0) {			/* the device went away */
			close(in);
			in = -1;
			sleep(1);
			continue;
		}
		moves = 0;
		for (int i = 0; i < n / (int)sizeof(e[0]); i++) {
			if (e[i].type == EV_ABS && e[i].code == ABS_X)
				x = e[i].value;
			else if (e[i].type == EV_ABS && e[i].code == ABS_Y)
				y = e[i].value;
			else if (e[i].type == EV_KEY && e[i].code == BTN_TOUCH)
				down = e[i].value;
			else if (e[i].type == EV_KEY && e[i].value == 1)	/* QEMU sends them here */
				key(e[i].code);
			else if (e[i].type == EV_SYN && e[i].code == SYN_REPORT) {
				if (down != was)
					finger(down - was, x, y);
				moves = down && down == was;
				was = down;
			}
		}
		if (moves)		/* the last of the movements that came together */
			finger(0, x, y);
	}
}
