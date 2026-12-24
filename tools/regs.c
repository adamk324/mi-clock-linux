// SPDX-License-Identifier: GPL-2.0
/* Print hardware registers: regs <address> <count> [...]. For finding faults. */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

int main(int argc, char **argv)
{
	int fd = open("/dev/mem", O_RDONLY | O_SYNC);

	for (int i = 1; fd >= 0 && i + 1 < argc; i += 2) {
		unsigned long at = strtoul(argv[i], 0, 0), n = strtoul(argv[i + 1], 0, 0);
		volatile uint32_t *m = mmap(0, 4096, PROT_READ, MAP_SHARED, fd, at & ~4095ul);

		if (m == MAP_FAILED)
			return 1;
		for (unsigned long o = at & 4095; n-- && o < 4096; o += 4) {
			uint32_t v = m[o / 4];

			if (v)
				printf("%lx %08x\n", (at & ~4095ul) + o, v);
		}
	}
	return fd < 0;
}
