// SPDX-License-Identifier: GPL-2.0
/*
 * Starts the clock's Wi-Fi chip. It does what Android's wmt_loader and
 * wmt_launcher do for MediaTek's driver: it registers the chip's drivers, tells
 * them which firmware patches there are, and answers their requests. The driver
 * loads the files themselves from /lib/firmware.
 *
 *   clock-wifi          stay in the background and answer; needs the modules
 *                       mtk_wmt_detect and those it depends on
 * After that, "echo 1 > /dev/wmtWifi" turns Wi-Fi on.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* drivers/misc/mediatek/connectivity/common: wmt_detect.h, wmt_dev.c, wmt_lib.h */
#define DETECT_SET_CHIP_ID	_IOW('w', 1, int)
#define DETECT_GET_SOC_CHIP_ID	_IOR('w', 3, int)
#define DETECT_DO_MODULE_INIT	_IOR('w', 4, int)
#define DETECT_MODULE_CLEANUP	_IOR('w', 5, int)
#define WMT_SET_STP_MODE	_IOW(0xa0, 5, int)
#define WMT_SET_PATCH_NUM	_IOW(0xa0, 14, int)
#define WMT_SET_PATCH_INFO	_IOW(0xa0, 15, char *)

#define STP_BTIF_FULL	3	/* the chip is on an internal serial link */
#define FM_COMM		2

struct patch_info {
	uint32_t seq;
	uint8_t address[4];
	char name[256];
};

static const char *const patches[] = {
	"ROMv2_lm_patch_1_0_hdr.bin", "ROMv2_lm_patch_1_1_hdr.bin"
};
#define PATCHES (int)(sizeof(patches) / sizeof(patches[0]))

static int fail(const char *what)
{
	fprintf(stderr, "clock-wifi: %s: %s\n", what, strerror(errno));
	return -1;
}

/*
 * Bytes 24 to 27 of a patch file say how many patches there are, which one this
 * is (4 bits each) and where in the chip's memory it goes.
 */
static int send_patches(int fd)
{
	struct patch_info p[PATCHES];

	memset(p, 0, sizeof(p));
	for (int i = 0; i < PATCHES; i++) {
		char path[300];
		uint8_t b[4];
		int f;

		snprintf(path, sizeof(path), "/lib/firmware/%s", patches[i]);
		f = open(path, O_RDONLY);
		if (f < 0 || pread(f, b, 4, 24) != 4)
			return fail(path);
		close(f);
		p[i].seq = b[0] & 15;
		if (b[0] >> 4 != PATCHES || p[i].seq < 1 || p[i].seq > PATCHES) {
			fprintf(stderr, "clock-wifi: %s: unexpected header %02x\n", path, b[0]);
			return -1;
		}
		memcpy(p[i].address, b, 4);
		p[i].address[0] = 0;
		strcpy(p[i].name, patches[i]);
	}
	if (ioctl(fd, WMT_SET_PATCH_NUM, PATCHES) < 0)
		return fail("patch count");
	for (int i = 0; i < PATCHES; i++)
		if (ioctl(fd, WMT_SET_PATCH_INFO, &p[i]) < 0)
			return fail("patch information");
	return 0;
}

static int register_drivers(void)
{
	int fd, id, r;

	fd = open("/dev/wmtdetect", O_RDWR);
	if (fd < 0)
		return fail("/dev/wmtdetect");
	id = ioctl(fd, DETECT_GET_SOC_CHIP_ID, 0);
	printf("clock-wifi: chip %#x\n", id);
	if (id <= 0)
		return -1;
	ioctl(fd, DETECT_SET_CHIP_ID, id);
	/* The search for separate chips uses the same driver name as what follows. */
	ioctl(fd, DETECT_MODULE_CLEANUP, id);
	r = ioctl(fd, DETECT_DO_MODULE_INIT, id);
	close(fd);
	/* It also fails when there is no Bluetooth, GPS or radio driver. */
	if (r && access("/dev/wmtWifi", F_OK)) {
		fprintf(stderr, "clock-wifi: starting the drivers failed: %d\n", r);
		return -1;
	}
	return 0;
}

int main(void)
{
	int fd, r;

	if (access("/dev/stpwmt", F_OK) && register_drivers())
		return 1;

	for (int i = 0; (fd = open("/dev/stpwmt", O_RDWR | O_NOCTTY)) < 0 && i < 30; i++)
		usleep(100000);
	if (fd < 0)
		return fail("/dev/stpwmt") ? 1 : 0;
	if (ioctl(fd, WMT_SET_STP_MODE, FM_COMM << 4 | STP_BTIF_FULL) < 0)
		return fail("link mode") ? 1 : 0;
	if (send_patches(fd))
		return 1;
	printf("clock-wifi: ready\n");
	fflush(stdout);
	if (daemon(0, 1))
		return fail("daemon") ? 1 : 0;

	for (;;) {
		struct pollfd p = { .fd = fd, .events = POLLIN };
		char cmd[256] = "";
		int n;

		if (poll(&p, 1, -1) <= 0 || !(p.revents & POLLIN))
			continue;
		n = read(fd, cmd, sizeof(cmd) - 1);
		if (n <= 0)
			continue;
		cmd[n] = 0;
		printf("clock-wifi: driver asks: %s\n", cmd);
		fflush(stdout);
		r = strcmp(cmd, "srh_patch") ? 0 : send_patches(fd);
		if (write(fd, r ? "fail" : "ok", r ? 4 : 2) < 0)
			fail("answer");
	}
}
