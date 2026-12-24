// SPDX-License-Identifier: MIT
/*
 * OpenGL ES 2 in memory, without a screen: draws a few scenes, checks some of
 * the pixels, and measures the speed.
 *   gl [picture.ppm]
 * Which driver does the drawing is up to the environment (gpu/gl.sh).
 * Everything is fetched with dlopen, so that it builds without Mesa.
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>

#define W 800
#define H 480
typedef unsigned int u;
typedef void *(*proc)(const char *);
static proc get;
#define F(ret, name, ...) static ret (*name)(__VA_ARGS__)
F(void *, eglGetPlatformDisplay, u, void *, const long *);
F(u, eglInitialize, void *, int *, int *);
F(u, eglBindAPI, u);
F(u, eglChooseConfig, void *, const int *, void **, int, int *);
F(void *, eglCreateContext, void *, void *, void *, const int *);
F(u, eglMakeCurrent, void *, void *, void *, void *);
F(int, eglGetError, void);
F(const char *, glGetString, u);
F(u, glGetError, void);
F(void, glGenTextures, int, u *);
F(void, glBindTexture, u, u);
F(void, glTexImage2D, u, int, int, int, int, int, u, u, const void *);
F(void, glTexParameteri, u, u, int);
F(void, glGenFramebuffers, int, u *);
F(void, glBindFramebuffer, u, u);
F(void, glFramebufferTexture2D, u, u, u, u, int);
F(u, glCheckFramebufferStatus, u);
F(void, glViewport, int, int, int, int);
F(void, glClearColor, float, float, float, float);
F(void, glClear, u);
F(u, glCreateShader, u);
F(void, glShaderSource, u, int, const char *const *, const int *);
F(void, glCompileShader, u);
F(void, glGetShaderiv, u, u, int *);
F(void, glGetShaderInfoLog, u, int, int *, char *);
F(u, glCreateProgram, void);
F(void, glAttachShader, u, u);
F(void, glBindAttribLocation, u, u, const char *);
F(void, glLinkProgram, u);
F(void, glGetProgramiv, u, u, int *);
F(void, glUseProgram, u);
F(void, glVertexAttribPointer, u, int, u, unsigned char, int, const void *);
F(void, glEnableVertexAttribArray, u);
F(void, glDrawArrays, u, int, int);
F(void, glEnable, u);
F(void, glDisable, u);
F(void, glBlendFunc, u, u);
F(void, glReadPixels, int, int, int, int, u, u, void *);
F(void, glFinish, void);

static void load(void)
{
	void *lib = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL);

	if (!lib) { printf("no libEGL: %s\n", dlerror()); exit(1); }
	get = (proc)dlsym(lib, "eglGetProcAddress");
#define G(name) if (!(*(void **)&name = dlsym(lib, #name)) && !(*(void **)&name = get(#name))) { printf("no %s\n", #name); exit(1); }
	G(eglGetPlatformDisplay) G(eglInitialize) G(eglBindAPI) G(eglChooseConfig) G(eglCreateContext)
	G(eglMakeCurrent) G(eglGetError) G(glGetString) G(glGetError) G(glGenTextures) G(glBindTexture)
	G(glTexImage2D) G(glTexParameteri) G(glGenFramebuffers) G(glBindFramebuffer)
	G(glFramebufferTexture2D) G(glCheckFramebufferStatus) G(glViewport) G(glClearColor) G(glClear)
	G(glCreateShader) G(glShaderSource) G(glCompileShader) G(glGetShaderiv) G(glGetShaderInfoLog)
	G(glCreateProgram) G(glAttachShader) G(glBindAttribLocation) G(glLinkProgram) G(glGetProgramiv)
	G(glUseProgram) G(glVertexAttribPointer) G(glEnableVertexAttribArray) G(glDrawArrays)
	G(glEnable) G(glDisable) G(glBlendFunc) G(glReadPixels) G(glFinish)
}

static u program(const char *fragment)
{
	static const char *vertex = "attribute vec2 p; attribute vec3 c; varying vec3 v;"
		"void main() { v = c; gl_Position = vec4(p, 0.0, 1.0); }";
	const char *source[2] = { vertex, fragment };
	u prog = glCreateProgram();
	int ok;

	for (int i = 0; i < 2; i++) {
		u s = glCreateShader(i ? 0x8B30 : 0x8B31);
		char log[600] = "";

		glShaderSource(s, 1, &source[i], NULL);
		glCompileShader(s);
		glGetShaderiv(s, 0x8B81, &ok);
		if (!ok) { glGetShaderInfoLog(s, sizeof(log), NULL, log); printf("shader: %s\n", log); exit(1); }
		glAttachShader(prog, s);
	}
	glBindAttribLocation(prog, 0, "p");
	glBindAttribLocation(prog, 1, "c");
	glLinkProgram(prog);
	glGetProgramiv(prog, 0x8B82, &ok);
	if (!ok) { printf("the program does not link\n"); exit(1); }
	return prog;
}

/* x, y, then a colour, or the place in the texture */
static const float triangle[] = { 0, .8, 1, 0, 0,  -.8, -.8, 0, 0, 1,  .8, -.8, 0, 1, 0 };
static const float whole[] = { -1, -1, 0, 0, 0,  1, -1, 1, 0, 0,  -1, 1, 0, 1, 0,  1, 1, 1, 1, 0 };
static float windows[8][20];
static unsigned char pixels[W * H * 4], image[256 * 256 * 4];
static u plain, textured;
static int wrong;

static void shape(const float *v, u prog, u mode, int n)
{
	glUseProgram(prog);
	glVertexAttribPointer(0, 2, 0x1406, 0, 20, v);
	glVertexAttribPointer(1, 3, 0x1406, 0, 20, v + 2);
	glDrawArrays(mode, 0, n);
}

static void scene(int which)
{
	glClearColor(.2, .4, .6, 1);
	glClear(0x4000);
	if (which == 1)
		shape(triangle, plain, 4, 3);
	if (which >= 2)
		shape(whole, textured, 5, 4);
	if (which == 3) {	/* like a desktop: eight half see-through windows */
		glEnable(0x0BE2);
		glBlendFunc(0x0302, 0x0303);
		for (int i = 0; i < 8; i++)
			shape(windows[i], textured, 5, 4);
		glDisable(0x0BE2);
	}
}

static void expect(const char *what, int x, int y, int r, int g, int b)
{
	unsigned char *p = pixels + (y * W + x) * 4;

	if (abs(p[0] - r) < 4 && abs(p[1] - g) < 4 && abs(p[2] - b) < 4)
		return;
	printf("WRONG %s at %d,%d: %d %d %d instead of %d %d %d\n", what, x, y, p[0], p[1], p[2], r, g, b);
	wrong++;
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

int main(int argc, char **argv)
{
	static const char *const names[] = { "clear", "triangle", "full picture", "eight windows" };
	static const int version[] = { 0x3098, 2, 0x3038 }, wanted[] = { 0x3040, 4, 0x3033, 0, 0x3038 };
	void *dpy, *config = NULL, *ctx;
	int n = 0;
	u tex[2], fb;

	setvbuf(stdout, NULL, _IOLBF, 0);
	load();
	dpy = eglGetPlatformDisplay(0x31DD, NULL, NULL);	/* surfaceless */
	if (!dpy || !eglInitialize(dpy, NULL, NULL)) { printf("EGL does not start: %x\n", eglGetError()); return 1; }
	eglBindAPI(0x30A0);
	eglChooseConfig(dpy, wanted, &config, 1, &n);
	ctx = eglCreateContext(dpy, n ? config : NULL, NULL, version);
	if (!ctx || !eglMakeCurrent(dpy, NULL, NULL, ctx)) { printf("no context: %x\n", eglGetError()); return 1; }
	printf("OpenGL: %s, %s\n", glGetString(0x1F01), glGetString(0x1F02));

	for (int y = 0; y < 256; y++)
		for (int x = 0; x < 256; x++) {
			unsigned char *p = image + (y * 256 + x) * 4;

			p[0] = x; p[1] = y; p[2] = 128; p[3] = 128;
		}
	glGenTextures(2, tex);
	for (int i = 0; i < 2; i++) {
		glBindTexture(0x0DE1, tex[i]);
		glTexParameteri(0x0DE1, 0x2801, 0x2601);
		glTexParameteri(0x0DE1, 0x2800, 0x2601);
		glTexParameteri(0x0DE1, 0x2802, 0x812F);
		glTexParameteri(0x0DE1, 0x2803, 0x812F);
		glTexImage2D(0x0DE1, 0, 0x1908, i ? 256 : W, i ? 256 : H, 0, 0x1908, 0x1401, i ? image : NULL);
	}
	glGenFramebuffers(1, &fb);
	glBindFramebuffer(0x8D40, fb);
	glFramebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, tex[0], 0);
	if (glCheckFramebufferStatus(0x8D40) != 0x8CD5) { printf("no picture to draw into\n"); return 1; }
	glViewport(0, 0, W, H);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	plain = program("precision mediump float; varying vec3 v; void main() { gl_FragColor = vec4(v, 1.0); }");
	textured = program("precision mediump float; varying vec3 v; uniform sampler2D t;"
			   "void main() { gl_FragColor = texture2D(t, v.xy); }");
	for (int i = 0; i < 8; i++) {
		memcpy(windows[i], whole, sizeof(whole));
		for (int k = 0; k < 4; k++) {
			windows[i][k * 5] = whole[k * 5] * .5 + (i % 4 - 1.5) * .3;
			windows[i][k * 5 + 1] = whole[k * 5 + 1] * .5 + (i / 4 - .5) * .8;
		}
	}

	for (int s = 0; s < 4; s++) {
		double start, cpu, t;
		int frames = 0;

		scene(s);
		glReadPixels(0, 0, W, H, 0x1908, 0x1401, pixels);
		if (s < 2)
			expect("background", 5, 5, 51, 102, 153);
		if (s == 1)
			expect("triangle", 400, 180, 85, 85, 85);
		if (s == 2) {
			expect("picture", 200, 120, 64, 64, 128);
			expect("picture", 600, 360, 192, 192, 128);
		}
		if (s == 3 && argc > 1) {
			FILE *f = fopen(argv[1], "w");

			fprintf(f, "P6 %d %d 255\n", W, H);
			for (int y = H - 1; y >= 0; y--)
				for (int x = 0; x < W; x++)
					fwrite(pixels + (y * W + x) * 4, 1, 3, f);
			fclose(f);
		}
		for (int i = 0; i < 5; i++) { scene(s); glFinish(); }
		start = now(); cpu = busy();
		do { scene(s); glFinish(); frames++; } while ((t = now() - start) < 3);
		printf("%-14s %7.1f pictures a second, %5.1f ms of processor time each\n",
		       names[s], frames / t, (busy() - cpu) * 1000 / frames);
	}
	printf("%d wrong, GL error %x\n", wrong, glGetError());
	return wrong != 0;
}
