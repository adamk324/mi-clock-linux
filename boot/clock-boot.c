// SPDX-License-Identifier: GPL-2.0
/*
 * Make a boot image on the clock itself, for its boot or recovery partition:
 *
 *   clock-boot <template> <payload> <output>
 *
 * payload is boot.gz of an update: the shim, Linux, its device tree and system.
 * template is the partition's present image. Its header, device tree section and
 * overlay are Xiaomi's; LK checks them, and they are not in our public updates.
 * tools/mkboot.py does the same on a PC.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KERNEL_ADDR	0x40080000
#define MAX_SIZE	(16 << 20)	/* of both partitions */

static uint32_t h[5];

static void sha1_block(const uint8_t *p)
{
	uint32_t w[80], v[5];

	for (int i = 0; i < 16; i++)
		w[i] = (uint32_t)p[4 * i] << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3];
	for (int i = 16; i < 80; i++) {
		uint32_t x = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16];

		w[i] = x << 1 | x >> 31;
	}
	memcpy(v, h, sizeof(v));
	for (int i = 0; i < 80; i++) {
		uint32_t f = i < 20 ? (v[1] & v[2]) | (~v[1] & v[3]) : i < 40 ? v[1] ^ v[2] ^ v[3] :
			     i < 60 ? (v[1] & v[2]) | (v[1] & v[3]) | (v[2] & v[3]) : v[1] ^ v[2] ^ v[3];
		uint32_t k = i < 20 ? 0x5a827999 : i < 40 ? 0x6ed9eba1 : i < 60 ? 0x8f1bbcdc : 0xca62c1d6;
		uint32_t t = (v[0] << 5 | v[0] >> 27) + f + v[4] + k + w[i];

		v[4] = v[3];
		v[3] = v[2];
		v[2] = v[1] << 30 | v[1] >> 2;
		v[1] = v[0];
		v[0] = t;
	}
	for (int i = 0; i < 5; i++)
		h[i] += v[i];
}

static uint8_t part[64];
static uint64_t hashed;

static void sha1_add(const void *data, uint32_t n)
{
	const uint8_t *p = data;

	while (n--) {
		part[hashed++ % 64] = *p++;
		if (hashed % 64 == 0)
			sha1_block(part);
	}
}

static void sha1_end(uint8_t *out)
{
	uint64_t bits = hashed * 8;
	uint8_t len[8];

	sha1_add("\x80", 1);
	while (hashed % 64 != 56)
		sha1_add("", 1);
	for (int i = 0; i < 8; i++)
		len[i] = bits >> (56 - 8 * i);
	sha1_add(len, 8);
	for (int i = 0; i < 20; i++)
		out[i] = h[i / 4] >> (24 - 8 * (i % 4));
}

static uint32_t get(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		p[i] = v >> (8 * i);
}

static int fail(const char *what)
{
	fprintf(stderr, "clock-boot: %s\n", what);
	return 1;
}

static uint32_t load(const char *path, uint8_t *to)
{
	FILE *f = fopen(path, "rb");
	size_t n = f ? fread(to, 1, MAX_SIZE, f) : 0;

	if (f)
		fclose(f);
	return n;
}

int main(int argc, char **argv)
{
	uint8_t *old = calloc(1, MAX_SIZE), *new = calloc(1, MAX_SIZE), *load_at = calloc(1, MAX_SIZE);
	/* An empty gzip file: LK stops when there is no ramdisk, but nothing reads it. */
	static const uint8_t ramdisk[2048] = { 0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 2, 3, 3 };
	uint32_t page, at, kernel, dtbo_size, dtb_size, size;
	struct { const uint8_t *data; uint32_t size; } s[5];
	FILE *f;

	if (argc != 4 || !old || !new || !load_at)
		return fail("usage: clock-boot <template> <payload> <output>");
	if (load(argv[1], old) < 4096 || memcmp(old, "ANDROID!", 8) || get(old + 40) != 2)
		return fail("the template is not a boot image, version 2");
	kernel = load(argv[2], load_at);
	if (kernel < 1 << 20 || load_at[0] != 0x1f || load_at[1] != 0x8b)
		return fail("the payload is not a gzip file");

	page = get(old + 36);
	if (page != 2048)
		return fail("unexpected page size");
#define PAGES(n) (((uint64_t)(n) + page - 1) / page * page)
	dtbo_size = get(old + 1632);
	dtb_size = get(old + 1648);
	if (PAGES(get(old + 8)) + PAGES(get(old + 16)) + PAGES(get(old + 24)) +
	    PAGES(dtbo_size) + PAGES(dtb_size) + page > MAX_SIZE)
		return fail("the template is damaged");
	at = page + PAGES(get(old + 8)) + PAGES(get(old + 16)) + PAGES(get(old + 24));
	s[0].data = load_at;				s[0].size = kernel;
	s[1].data = ramdisk;				s[1].size = sizeof(ramdisk);
	s[2].data = NULL;				s[2].size = 0;
	s[3].data = old + at;				s[3].size = dtbo_size;
	s[4].data = old + at + PAGES(dtbo_size);	s[4].size = dtb_size;
	if (dtb_size < 64 || (get(s[4].data) != 0x1eabb7d7 && get(s[4].data) != 0xedfe0dd0))
		return fail("the template has no device tree");

	memcpy(new, old, 1660);
	put(new + 8, kernel);
	put(new + 12, KERNEL_ADDR);
	put(new + 16, sizeof(ramdisk));
	put(new + 24, 0);
	memset(new + 64, 0, 512);
	strcpy((char *)new + 64, "bootopt=64S3,32N2,64N2");	/* the last 64: start in AArch64 */
	memset(new + 576, 0, 32);
	h[0] = 0x67452301; h[1] = 0xefcdab89; h[2] = 0x98badcfe; h[3] = 0x10325476; h[4] = 0xc3d2e1f0;
	size = page;
	for (int i = 0; i < 5; i++) {
		uint8_t n[4];

		if (size + PAGES(s[i].size) > MAX_SIZE)
			return fail("the new image is too big for the partition");
		if (i == 3) {
			put(new + 1636, dtbo_size ? size : 0);
			put(new + 1640, 0);
		}
		if (s[i].size)
			memcpy(new + size, s[i].data, s[i].size);
		size += PAGES(s[i].size);
		put(n, s[i].size);
		sha1_add(s[i].data, s[i].size);
		sha1_add(n, 4);
	}
	sha1_end(new + 576);

	f = fopen(argv[3], "wb");
	if (!f || fwrite(new, 1, size, f) != size || fclose(f))
		return fail("cannot write the output");
	return 0;
}
