// SPDX-License-Identifier: MIT
/*
 * Shows pictures on the clock's screen through the graphics system (KMS).
 *   show plain [seconds]	a test picture drawn by the processor
 *   show gl [seconds]		moving graphics, drawn by OpenGL straight into the
 *				memory that the display chip shows
 *   show own [seconds]		the same, but into the GPU's own memory and not shown,
 *				to see what the display's memory costs
 * PARTS=1 draws only the background, 2 also the triangle, 3 (or nothing) everything.
 * The panel is 480x800 and mounted on its side: what is right for the eye is up in memory.
 */
#define _GNU_SOURCE
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#define W 800		/* as the eye sees it */
#define H 480
typedef unsigned int u;

struct picture { uint32_t handle, fb, pitch, *mem; int dmabuf; };
static struct picture pic[3];
static int card;
static uint32_t crtc, connector;
static struct drm_mode_modeinfo mode;
static volatile sig_atomic_t stop;

static void on_signal(int s) { (void)s; stop = 1; }

static void need(int bad, const char *what)
{
	if (!bad)
		return;
	printf("%s: %s\n", what, strerror(errno));
	exit(1);
}

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static double busy(void)
{
	struct rusage r;

	getrusage(RUSAGE_SELF, &r);
	return r.ru_utime.tv_sec + r.ru_stime.tv_sec + (r.ru_utime.tv_usec + r.ru_stime.tv_usec) / 1e6;
}

static void open_card(void)
{
	uint32_t crtcs[4], connectors[4], encoders[4], fbs[4];
	struct drm_mode_modeinfo modes[4];
	uint32_t props[32]; uint64_t values[32];

	for (int i = 0; i < 4; i++) {
		char path[40], name[32] = "";
		struct drm_version v = { .name = name, .name_len = 31 };
		struct drm_mode_card_res res = {
			.crtc_id_ptr = (uintptr_t)crtcs, .count_crtcs = 4,
			.connector_id_ptr = (uintptr_t)connectors, .count_connectors = 4,
			.encoder_id_ptr = (uintptr_t)encoders, .count_encoders = 4,
			.fb_id_ptr = (uintptr_t)fbs, .count_fbs = 4,
		};
		struct drm_mode_get_connector c = {
			.modes_ptr = (uintptr_t)modes, .count_modes = 4,
			.props_ptr = (uintptr_t)props, .prop_values_ptr = (uintptr_t)values, .count_props = 32,
			.encoders_ptr = (uintptr_t)encoders, .count_encoders = 4,
		};

		sprintf(path, "/dev/dri/card%d", i);
		card = open(path, O_RDWR | O_CLOEXEC);
		if (card < 0)
			continue;
		if (ioctl(card, DRM_IOCTL_VERSION, &v) || strcmp(name, "clockdrm")) {
			close(card);
			continue;
		}
		need(ioctl(card, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0, "resources");
		crtc = crtcs[0];
		connector = connectors[0];
		{	/* only a question without room for modes makes the driver look for them */
			struct drm_mode_get_connector probe = { .connector_id = connector };

			need(ioctl(card, DRM_IOCTL_MODE_GETCONNECTOR, &probe) < 0, "connector");
		}
		c.connector_id = connector;
		need(ioctl(card, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0, "connector");
		if (!c.count_modes) { printf("no mode\n"); exit(1); }
		mode = modes[0];
		printf("display: %s, %dx%d\n", path, mode.hdisplay, mode.vdisplay);
		return;
	}
	printf("the display driver is not there\n");
	exit(1);
}

static void make_pictures(void)
{
	for (int i = 0; i < 3; i++) {
		struct picture *p = &pic[i];
		struct drm_mode_create_dumb d = { .width = H, .height = W, .bpp = 32 };
		struct drm_mode_map_dumb m = { 0 };
		struct drm_mode_fb_cmd2 f = { .width = H, .height = W, .pixel_format = DRM_FORMAT_XRGB8888 };
		struct drm_prime_handle ph = { .flags = DRM_CLOEXEC | DRM_RDWR };

		need(ioctl(card, DRM_IOCTL_MODE_CREATE_DUMB, &d) < 0, "memory for a picture");
		p->handle = m.handle = f.handles[0] = ph.handle = d.handle;
		p->pitch = f.pitches[0] = d.pitch;
		need(ioctl(card, DRM_IOCTL_MODE_ADDFB2, &f) < 0, "picture");
		p->fb = f.fb_id;
		need(ioctl(card, DRM_IOCTL_MODE_MAP_DUMB, &m) < 0, "map");
		p->mem = mmap(NULL, d.size, PROT_READ | PROT_WRITE, MAP_SHARED, card, m.offset);
		need(p->mem == MAP_FAILED, "mmap");
		need(ioctl(card, DRM_IOCTL_PRIME_HANDLE_TO_FD, &ph) < 0, "sharing");
		p->dmabuf = ph.fd;
	}
}

static void show_first(int i)
{
	struct drm_mode_crtc c = {
		.set_connectors_ptr = (uintptr_t)&connector, .count_connectors = 1,
		.crtc_id = crtc, .fb_id = pic[i].fb, .mode_valid = 1, .mode = mode,
	};

	need(ioctl(card, DRM_IOCTL_MODE_SETCRTC, &c) < 0, "showing");
}

static void hide(void)
{
	struct drm_mode_crtc c = { .crtc_id = crtc };

	ioctl(card, DRM_IOCTL_MODE_SETCRTC, &c);
}

/* Shows picture i after the current one is through, and waits until it is there. */
static int flip(int i)
{
	struct drm_mode_crtc_page_flip f = {
		.crtc_id = crtc, .fb_id = pic[i].fb, .flags = DRM_MODE_PAGE_FLIP_EVENT };
	struct pollfd p = { .fd = card, .events = POLLIN };
	char buf[256];

	if (ioctl(card, DRM_IOCTL_MODE_PAGE_FLIP, &f) < 0) {
		printf("flip: %s\n", strerror(errno));
		return -1;
	}
	while (poll(&p, 1, 1000) < 0 && errno == EINTR)
		;
	if (!(p.revents & POLLIN) || read(card, buf, sizeof(buf)) <= 0) {
		printf("the display chip does not say when the picture is there\n");
		return -1;
	}
	return 0;
}

static void dot(struct picture *p, int x, int y, uint32_t rgb)
{
	p->mem[(W - 1 - x) * p->pitch / 4 + y] = rgb;
}

/* Corners: red, green, white, blue, clockwise from the top left; a bar that moves. */
static void test_picture(struct picture *p, int bar)
{
	for (int x = 0; x < W; x++)
		for (int y = 0; y < H; y++) {
			uint32_t c = (x * 255 / W) << 16 | (y * 255 / H) << 8 | 0x40;

			if (x < 80 && y < 80) c = 0xff0000;
			if (x >= W - 80 && y < 80) c = 0x00ff00;
			if (x >= W - 80 && y >= H - 80) c = 0xffffff;
			if (x < 80 && y >= H - 80) c = 0x0000ff;
			if (y > 220 && y < 260 && x >= bar && x < bar + 60) c = 0xffffff;
			dot(p, x, y, c);
		}
}

static void plain(double seconds)
{
	double start, t;
	int n = 0;

	for (int i = 0; i < 3; i++)
		test_picture(&pic[i], 120 + i * 200);
	show_first(0);
	start = now();
	while (!stop && n < 180 && !flip(++n % 2 ? 1 : 0))
		;
	t = now() - start;
	printf("%d changes in %.2f s: %.2f a second\n", n, t, n / t);
	for (n = 0; !stop && now() - start < seconds; n++)
		if (flip(n % 3)) break; else usleep(300000);
}

/* ---- OpenGL ---- */
typedef void *(*proc)(const char *);
static proc get;
static void *lib;
static void *fn(const char *name)
{
	void *p = dlsym(lib, name);

	if (!p) p = get(name);
	if (!p) { printf("no %s\n", name); exit(1); }
	return p;
}
#define C(ret, name, args) ((ret (*) args)fn(#name))

static u shader(u type, const char *source)
{
	u s = C(u, glCreateShader, (u))(type);
	char log[800] = "";
	int ok;

	C(void, glShaderSource, (u, int, const char *const *, const int *))(s, 1, &source, NULL);
	C(void, glCompileShader, (u))(s);
	C(void, glGetShaderiv, (u, u, int *))(s, 0x8B81, &ok);
	if (!ok) {
		C(void, glGetShaderInfoLog, (u, int, int *, char *))(s, 800, NULL, log);
		printf("shader: %s\n", log);
		exit(1);
	}
	return s;
}

static void gl(double seconds, int own)
{
	static const int version[] = { 0x3098, 2, 0x3038 };
	static const float whole[] = { -1, -1, 1, -1, -1, 1, 1, 1 }, tri[] = { 0, 1, -.87, -.5, .87, -.5 };
	/* s: size, m: middle, r: angle. The last line turns the picture for the panel. */
	static const char *vertex = "attribute vec2 p; uniform vec2 s, m; uniform float r; uniform vec4 a, b; varying vec4 v;"
		"void main() { v = mix(a, b, clamp(p.y * 0.5 + 0.5, 0.0, 1.0)); vec2 q = vec2(p.x * cos(r) - p.y * sin(r), p.x * sin(r) + p.y * cos(r));"
		"q = q * s + m; gl_Position = vec4(-q.y, -q.x, 0.0, 1.0); }";
	static const char *fragment = "precision mediump float; varying vec4 v;"
		"void main() { gl_FragColor = v; }";	/* a small GPU: little work for each pixel */
	void *(*image)(void *, void *, u, void *, const int *), *dpy, *ctx, *config = NULL;
	void (*uniform1)(int, float), (*uniform2)(int, float, float), (*uniform4)(int, float, float, float, float);
	void (*attribute)(u, int, u, unsigned char, int, const void *), (*draw)(u, int, int), (*finish)(void);
	void (*bind)(u, u);
	int s, m, r, a, b, n = 0, late = 0;
	double start, cpu, t, last, work = 0;
	u fbo[3], tex[3], prog;

	lib = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL);
	if (!lib) { printf("no libEGL\n"); exit(1); }
	get = (proc)dlsym(lib, "eglGetProcAddress");
	dpy = C(void *, eglGetPlatformDisplay, (u, void *, const long *))(0x31DD, NULL, NULL);
	if (!C(u, eglInitialize, (void *, int *, int *))(dpy, NULL, NULL)) { printf("EGL does not start\n"); exit(1); }
	C(u, eglBindAPI, (u))(0x30A0);
	ctx = C(void *, eglCreateContext, (void *, void *, void *, const int *))(dpy, config, NULL, version);
	if (!ctx || !C(u, eglMakeCurrent, (void *, void *, void *, void *))(dpy, NULL, NULL, ctx)) { printf("no context\n"); exit(1); }
	printf("OpenGL: %s\n", C(const char *, glGetString, (u))(0x1F01));

	image = (void *)fn("eglCreateImageKHR");
	bind = (void *)fn("glBindFramebuffer");
	C(void, glGenTextures, (int, u *))(3, tex);
	C(void, glGenFramebuffers, (int, u *))(3, fbo);
	for (int i = 0; i < 3; i++) {
		int at[] = { 0x3057, H, 0x3056, W, 0x3271, DRM_FORMAT_XRGB8888, 0x3272, pic[i].dmabuf,
			     0x3273, 0, 0x3274, (int)pic[i].pitch,
			     0x3443, 0, 0x3444, 0 /* line by line */, 0x3038 };
		void *img = image(dpy, NULL, 0x3270, NULL, at);

		if (!img) { printf("the GPU cannot use the display's memory: %x\n", C(int, eglGetError, (void))()); exit(1); }
		C(void, glBindTexture, (u, u))(0x0DE1, tex[i]);
		C(void, glTexParameteri, (u, u, int))(0x0DE1, 0x2801, 0x2601);
		if (own)
			C(void, glTexImage2D, (u, int, int, int, int, int, u, u, const void *))
				(0x0DE1, 0, 0x1908, H, W, 0, 0x1908, 0x1401, NULL);
		else
			C(void, glEGLImageTargetTexture2DOES, (u, void *))(0x0DE1, img);
		bind(0x8D40, fbo[i]);
		C(void, glFramebufferTexture2D, (u, u, u, u, int))(0x8D40, 0x8CE0, 0x0DE1, tex[i], 0);
		if (C(u, glCheckFramebufferStatus, (u))(0x8D40) != 0x8CD5) { printf("the GPU cannot draw into the display's memory\n"); exit(1); }
	}
	prog = C(u, glCreateProgram, (void))();
	C(void, glAttachShader, (u, u))(prog, shader(0x8B31, vertex));
	C(void, glAttachShader, (u, u))(prog, shader(0x8B30, fragment));
	C(void, glBindAttribLocation, (u, u, const char *))(prog, 0, "p");
	C(void, glLinkProgram, (u))(prog);
	C(void, glUseProgram, (u))(prog);
#define L(name) C(int, glGetUniformLocation, (u, const char *))(prog, name)
	s = L("s"); m = L("m"); r = L("r"); a = L("a"); b = L("b");
	uniform1 = (void *)fn("glUniform1f"); uniform2 = (void *)fn("glUniform2f"); uniform4 = (void *)fn("glUniform4f");
	attribute = (void *)fn("glVertexAttribPointer"); draw = (void *)fn("glDrawArrays"); finish = (void *)fn("glFinish");
	C(void, glEnableVertexAttribArray, (u))(0);
	C(void, glViewport, (int, int, int, int))(0, 0, H, W);
	void (*enable)(u) = (void *)fn("glEnable"), (*disable)(u) = (void *)fn("glDisable");
	C(void, glBlendFunc, (u, u))(0x0302, 0x0303);

	int parts = getenv("PARTS") ? atoi(getenv("PARTS")) : 3;
	last = start = now(); cpu = busy();
	while (!stop && (t = now() - start) < seconds) {
		double before = now();

		bind(0x8D40, fbo[n % 3]);
		attribute(0, 2, 0x1406, 0, 0, whole);
		uniform1(r, 0); uniform2(s, 1, 1); uniform2(m, 0, 0);
		uniform4(a, .02, .05, .15, 1); uniform4(b, .1, .3, .6, 1);
		disable(0x0BE2);
		draw(5, 0, 4);
		attribute(0, 2, 0x1406, 0, 0, tri);
		uniform2(s, .45, .75); uniform1(r, t * 1.2);
		uniform4(a, 1, .3, .1, 1); uniform4(b, 1, .9, .2, 1);
		if (parts > 1)
			draw(4, 0, 3);
		attribute(0, 2, 0x1406, 0, 0, whole);
		uniform1(r, 0);
		enable(0x0BE2);
		for (int i = 0; i < 6 && parts > 2; i++) {	/* see-through windows that float about */
			uniform2(s, .2, .3);
			uniform2(m, sin(t * .7 + i) * .7, cos(t * .9 + i * 1.7) * .6);
			uniform4(a, i % 3 == 0, i % 3 == 1, i % 3 == 2, .35); uniform4(b, 1, 1, 1, .35);
			draw(5, 0, 4);
		}
		finish();
		work += now() - before;
		if (own)
			;
		else if (!n)
			show_first(0);
		else if (flip(n % 3))
			break;
		if (n > 1 && now() - last > .025)
			late++;
		last = now();
		n++;
	}
	printf("%d pictures in %.1f s: %.1f a second; %.1f ms to draw one, %.1f ms of it processor time; %d late\n",
	       n, t, n / t, work * 1000 / n, (busy() - cpu) * 1000 / n, late);
	printf("GL error %x\n", C(u, glGetError, (void))());
}

int main(int argc, char **argv)
{
	double seconds = argc > 2 ? atof(argv[2]) : 10;

	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	open_card();
	make_pictures();
	if (argc > 1 && (!strcmp(argv[1], "gl") || !strcmp(argv[1], "own")))
		gl(seconds, argv[1][0] == 'o');
	else
		plain(seconds);
	hide();
	return 0;
}
