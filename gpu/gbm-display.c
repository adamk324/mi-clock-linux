// SPDX-License-Identifier: MIT
/*
 * For the window manager (LD_PRELOAD): pictures for the screen in memory of the display.
 *
 * The display chip reads a picture from one unbroken piece of memory, and the GPU's driver
 * takes scattered pages. The GPU can draw into the display's memory, though. Programs get
 * such memory from libgbm; this answers for it when it is asked on behalf of the clock's
 * display ("clockdrm"), and leaves everything else to the real one.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define MAGIC 0x636c6f636b67626dull	/* a real one starts with a pointer */
struct thing {
	uint64_t magic;
	int fd;
	uint32_t width, height, format, stride, handle;
	void *user;
	void (*destroy)(void *, void *);
	struct thing *device;
};
union gbm_bo_handle { void *ptr; int32_t s32; uint32_t u32; int64_t s64; uint64_t u64; };

static int ours(const void *p) { return p && *(const uint64_t *)p == MAGIC; }
#define REAL(name) ((__typeof__(&name))dlsym(RTLD_NEXT, #name))

/*
 * The programs that the window manager starts do not need this. But they need more memory
 * for their threads: Alpine gives a thread 128 KB, and Mesa's PowerVR driver wants more than
 * that at once, in a thread of its OpenGL part. The C library takes the largest size that a
 * library asks for at the start, and threads.so is there only to ask for 4 MB.
 */
#define THREADS "/usr/lib/clock-gpu/threads.so"
__attribute__((constructor)) static void begin(void)
{
	if (access(THREADS, R_OK))
		unsetenv("LD_PRELOAD");
	else
		setenv("LD_PRELOAD", THREADS, 1);
	unsetenv("LD_LIBRARY_PATH");
}

struct thing *gbm_create_device(int fd)
{
	char name[16] = "";
	struct drm_version v = { .name = name, .name_len = 15 };
	struct thing *d;

	if (ioctl(fd, DRM_IOCTL_VERSION, &v) || strcmp(name, "clockdrm"))
		return REAL(gbm_create_device)(fd);
	d = calloc(1, sizeof(*d));
	if (d) { d->magic = MAGIC; d->fd = fd; }
	return d;
}

void gbm_device_destroy(struct thing *d)
{
	if (!ours(d)) { REAL(gbm_device_destroy)(d); return; }
	d->magic = 0;
	free(d);
}

int gbm_device_get_fd(struct thing *d) { return ours(d) ? d->fd : REAL(gbm_device_get_fd)(d); }

const char *gbm_device_get_backend_name(struct thing *d)
{
	return ours(d) ? "clockdrm" : REAL(gbm_device_get_backend_name)(d);
}

static struct thing *create(struct thing *d, uint32_t w, uint32_t h, uint32_t format)
{
	struct drm_mode_create_dumb c = { .width = w, .height = h, .bpp = 32 };
	struct thing *b;

	if (format != DRM_FORMAT_XRGB8888 && format != DRM_FORMAT_ARGB8888) { errno = EINVAL; return NULL; }
	if (ioctl(d->fd, DRM_IOCTL_MODE_CREATE_DUMB, &c) < 0)
		return NULL;
	b = calloc(1, sizeof(*b));
	if (!b)
		return NULL;
	*b = (struct thing){ .magic = MAGIC, .fd = d->fd, .width = w, .height = h, .format = format,
			     .stride = c.pitch, .handle = c.handle, .device = d };
	return b;
}

struct thing *gbm_bo_create(struct thing *d, uint32_t w, uint32_t h, uint32_t format, uint32_t flags)
{
	return ours(d) ? create(d, w, h, format) : REAL(gbm_bo_create)(d, w, h, format, flags);
}

struct thing *gbm_bo_create_with_modifiers(struct thing *d, uint32_t w, uint32_t h, uint32_t format,
					   const uint64_t *m, const unsigned int n)
{
	return ours(d) ? create(d, w, h, format) : REAL(gbm_bo_create_with_modifiers)(d, w, h, format, m, n);
}

struct thing *gbm_bo_create_with_modifiers2(struct thing *d, uint32_t w, uint32_t h, uint32_t format,
					    const uint64_t *m, const unsigned int n, uint32_t flags)
{
	return ours(d) ? create(d, w, h, format) : REAL(gbm_bo_create_with_modifiers2)(d, w, h, format, m, n, flags);
}

void gbm_bo_destroy(struct thing *b)
{
	struct drm_mode_destroy_dumb x;

	if (!ours(b)) { REAL(gbm_bo_destroy)(b); return; }
	if (b->destroy)
		b->destroy(b, b->user);
	x.handle = b->handle;
	ioctl(b->fd, DRM_IOCTL_MODE_DESTROY_DUMB, &x);
	b->magic = 0;
	free(b);
}

static int export(struct thing *b)
{
	struct drm_prime_handle p = { .handle = b->handle, .flags = DRM_CLOEXEC | DRM_RDWR };

	return ioctl(b->fd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &p) < 0 ? -1 : p.fd;
}

int gbm_bo_get_fd(struct thing *b) { return ours(b) ? export(b) : REAL(gbm_bo_get_fd)(b); }
int gbm_bo_get_fd_for_plane(struct thing *b, int p) { return ours(b) ? export(b) : REAL(gbm_bo_get_fd_for_plane)(b, p); }
uint32_t gbm_bo_get_width(struct thing *b) { return ours(b) ? b->width : REAL(gbm_bo_get_width)(b); }
uint32_t gbm_bo_get_height(struct thing *b) { return ours(b) ? b->height : REAL(gbm_bo_get_height)(b); }
uint32_t gbm_bo_get_format(struct thing *b) { return ours(b) ? b->format : REAL(gbm_bo_get_format)(b); }
uint32_t gbm_bo_get_stride(struct thing *b) { return ours(b) ? b->stride : REAL(gbm_bo_get_stride)(b); }
uint32_t gbm_bo_get_stride_for_plane(struct thing *b, int p) { return ours(b) ? b->stride : REAL(gbm_bo_get_stride_for_plane)(b, p); }
uint32_t gbm_bo_get_offset(struct thing *b, int p) { return ours(b) ? 0 : REAL(gbm_bo_get_offset)(b, p); }
uint64_t gbm_bo_get_modifier(struct thing *b) { return ours(b) ? DRM_FORMAT_MOD_LINEAR : REAL(gbm_bo_get_modifier)(b); }
int gbm_bo_get_plane_count(struct thing *b) { return ours(b) ? 1 : REAL(gbm_bo_get_plane_count)(b); }
struct thing *gbm_bo_get_device(struct thing *b) { return ours(b) ? b->device : REAL(gbm_bo_get_device)(b); }

union gbm_bo_handle gbm_bo_get_handle(struct thing *b)
{
	return ours(b) ? (union gbm_bo_handle){ .u32 = b->handle } : REAL(gbm_bo_get_handle)(b);
}

union gbm_bo_handle gbm_bo_get_handle_for_plane(struct thing *b, int p)
{
	return ours(b) ? (union gbm_bo_handle){ .u32 = b->handle } : REAL(gbm_bo_get_handle_for_plane)(b, p);
}

void gbm_bo_set_user_data(struct thing *b, void *data, void (*destroy)(void *, void *))
{
	if (!ours(b)) { REAL(gbm_bo_set_user_data)(b, data, destroy); return; }
	b->user = data;
	b->destroy = destroy;
}

void *gbm_bo_get_user_data(struct thing *b) { return ours(b) ? b->user : REAL(gbm_bo_get_user_data)(b); }
