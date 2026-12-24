// SPDX-License-Identifier: GPL-2.0
/*
 * Where one of Android's logical partitions lies inside "super":
 *
 *   clock-super <super device> <name>     prints a table for dmsetup
 *
 * The format is system/core/fs_mgr/liblp/include/liblp/metadata_format.h of Android.
 * Only reads.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint8_t meta[1 << 17];
static uint32_t u32(size_t at) { uint32_t v = 0; if (at + 4 <= sizeof(meta)) memcpy(&v, meta + at, 4); return v; }
static uint64_t u64(size_t at) { return u32(at) | (uint64_t)u32(at + 4) << 32; }

int main(int argc, char **argv)
{
	uint32_t head, parts, n_parts, part_size, extents, n_extents, extent_size;
	uint64_t to = 0;
	FILE *f;

	if (argc != 3) {
		fprintf(stderr, "usage: clock-super <super device> <partition>\n");
		return 2;
	}
	f = fopen(argv[1], "rb");
	/* 4 KB reserved, twice 4 KB of geometry, then the first copy of the metadata */
	if (!f || fseek(f, 12288, SEEK_SET) || fread(meta, 1, sizeof(meta), f) != sizeof(meta)) {
		fprintf(stderr, "cannot read %s\n", argv[1]);
		return 1;
	}
	fclose(f);
	if (u32(0) != 0x414c5030) {	/* "0PLA" */
		fprintf(stderr, "no Android partitions in there\n");
		return 1;
	}
	head = u32(8);
	parts = head + u32(80); n_parts = u32(84); part_size = u32(88);
	extents = head + u32(92); n_extents = u32(96); extent_size = u32(100);
	for (uint32_t i = 0; i < n_parts && i < 64; i++) {
		size_t p = parts + (size_t)i * part_size;
		uint32_t first = u32(p + 40), count = u32(p + 44);

		if (p + 52 > sizeof(meta) || strncmp((char *)meta + p, argv[2], 36))
			continue;
		if (!count || first + count > n_extents)
			break;
		for (uint32_t k = first; k < first + count; k++) {
			size_t e = extents + (size_t)k * extent_size;

			if (u32(e + 8) != 0 || u32(e + 20) != 0)	/* not linear, or on another device */
				return 1;
			printf("%llu %llu linear %s %llu\n", (unsigned long long)to, (unsigned long long)u64(e),
			       argv[1], (unsigned long long)u64(e + 12));
			to += u64(e);
		}
		return 0;
	}
	fprintf(stderr, "there is no partition \"%s\"\n", argv[2]);
	return 1;
}
