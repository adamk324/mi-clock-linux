// SPDX-License-Identifier: GPL-2.0
/*
 * Connect the clock's Bluetooth to Linux's own Bluetooth system (BlueZ).
 *
 *   clock-bt [BT_Addr]
 *
 * MediaTek's driver offers the chip as /dev/stpbt, a plain stream of HCI packets.
 * This turns it on, sends the settings that Android would send from its BT_Addr
 * file (the clock's address, radio and sleep settings), and then passes packets
 * between it and /dev/vhci, where they show up as a normal hci0. It runs for as
 * long as Bluetooth is on; closing /dev/stpbt turns the chip's Bluetooth off.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { COMMAND = 1, ACL, SCO, EVENT, VENDOR = 0xff };

static int chip, host = -1;
static uint8_t in[8192];	/* from the chip; packets can come in parts */
static int have;

/* Length of the packet at the start of the buffer, 0: not known yet, -1: nonsense. */
static int packet(void)
{
	if (!have)
		return 0;
	switch (in[0]) {
	case ACL:	return have < 5 ? 0 : 5 + (in[3] | in[4] << 8);
	case SCO:	return have < 4 ? 0 : 4 + in[3];
	case EVENT:	return have < 3 ? 0 : 3 + in[2];
	}
	return -1;
}

static void drop(int n)
{
	have -= n;
	memmove(in, in + n, have);
}

static int fill(void)
{
	int n = read(chip, in + have, sizeof(in) - have > 2048 ? 2048 : sizeof(in) - have);

	if (n < 0 && (errno == EAGAIN || errno == EINTR))
		return 0;
	if (n <= 0) {
		perror("clock-bt: reading from the chip");
		return -1;
	}
	have += n;
	return n;
}

static int send_chip(const uint8_t *p, int n)
{
	for (int tries = 0; tries < 400; tries++) {
		int r = write(chip, p, n);

		if (r == n)
			return 0;
		if (r >= 0 || (errno != EAGAIN && errno != EINTR))
			break;
		usleep(5000);		/* its queue is full */
	}
	perror("clock-bt: writing to the chip");
	return -1;
}

/* Send a command and wait for "command complete". */
static int command(const char *name, int opcode, const uint8_t *data, int n)
{
	uint8_t c[4 + 32] = { COMMAND, opcode & 255, opcode >> 8, n };

	memcpy(c + 4, data, n);
	if (send_chip(c, 4 + n))
		return -1;
	for (int i = 0; i < 30; i++) {
		struct pollfd p = { .fd = chip, .events = POLLIN };
		int len;

		if (poll(&p, 1, 100) > 0 && fill() < 0)
			return -1;
		while ((len = packet()) && (len < 0 || len <= have)) {
			int ours = len >= 7 && in[0] == EVENT && in[1] == 0x0e &&
				   in[4] == (opcode & 255) && in[5] == opcode >> 8;
			int status = ours ? in[6] : 0;

			drop(len < 0 ? 1 : len);
			if (ours) {
				printf("clock-bt: %s: %s (%d)\n", name, status ? "refused" : "ok", status);
				return status ? 1 : 0;
			}
		}
	}
	printf("clock-bt: %s: no answer\n", name);
	return -1;
}

static int settings(const char *path)
{
	uint8_t s[36], address[6];	/* address, voice 2, codec 4, radio 6, sleep 7, features 2, power 3 ... */
	FILE *f = fopen(path, "rb");
	int n = f ? fread(s, 1, sizeof(s), f) : 0;

	if (f)
		fclose(f);
	if (n != sizeof(s)) {
		printf("clock-bt: no settings in %s; using the chip's own\n", path);
		return 0;
	}
	for (int i = 0; i < 6; i++)
		address[i] = s[5 - i];
	if (command("address", 0xfc1a, address, 6) < 0 || command("radio", 0xfc79, s + 12, 6) < 0 ||
	    command("transmit power", 0xfc93, s + 27, 3) < 0 || command("sleep", 0xfc7a, s + 18, 7) < 0)
		return -1;
	return 0;
}

int main(int argc, char **argv)
{
	uint8_t p[4096];

	setvbuf(stdout, NULL, _IOLBF, 0);
	chip = open("/dev/stpbt", O_RDWR | O_CLOEXEC);
	if (chip < 0) {
		perror("clock-bt: /dev/stpbt");
		return 1;
	}
	printf("clock-bt: the chip's Bluetooth is on\n");
	if ((argc > 1 && settings(argv[1])) || command("reset", 0x0c03, p, 0))
		return 1;

	host = open("/dev/vhci", O_RDWR | O_CLOEXEC);
	if (host < 0 || write(host, (uint8_t[]){ VENDOR, 0 }, 2) != 2) {
		perror("clock-bt: /dev/vhci");
		return 1;
	}
	printf("clock-bt: ready\n");

	for (;;) {
		struct pollfd w[2] = { { .fd = chip, .events = POLLIN }, { .fd = host, .events = POLLIN } };
		int len;

		if (poll(w, 2, -1) < 0 && errno != EINTR)
			return 1;
		if (w[0].revents && fill() < 0)
			return 1;
		while ((len = packet()) && (len < 0 || len <= have)) {
			if (len < 0) {
				printf("clock-bt: dropped byte %02x\n", in[0]);
				drop(1);
				continue;
			}
			if (len > (int)sizeof(in) - 1) {
				printf("clock-bt: a packet of %d bytes\n", len);
				return 1;
			}
			if (write(host, in, len) != len)
				perror("clock-bt: to Linux");
			if (len == 4 && in[1] == 0x10) {	/* the chip was reset: start again */
				printf("clock-bt: the chip reports a hardware error\n");
				return 1;
			}
			drop(len);
		}
		if (w[1].revents) {
			int n = read(host, p, sizeof(p));

			if (n < 0 && (errno == EAGAIN || errno == EINTR))
				continue;
			if (n <= 0)
				return 1;
			if (p[0] != VENDOR && send_chip(p, n))
				return 1;
		}
	}
}
