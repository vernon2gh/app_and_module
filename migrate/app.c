#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <sys/mman.h>

static void sig_handler(int sig)
{
	(void)sig;
}

int main(int argc, char *argv[])
{
	unsigned long size, off;
	char *buf;

	if (argc < 2) {
		printf("Usage: %s <size_in_MB>\n", argv[0]);
		return -EINVAL;
	}

	signal(SIGINT, sig_handler);
	signal(SIGTERM, sig_handler);

	size = strtoul(argv[1], NULL, 10) * 1024UL * 1024UL;
	buf = mmap(NULL, size, PROT_READ | PROT_WRITE,
		   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	madvise(buf, size, MADV_NOHUGEPAGE);
	for (off = 0; off < size / 2; off += 4096)
		buf[off] = (char)(((off >> 12) & 0x7f) | 1);

	pause();

	for (off = 0; off < size / 2; off += 4096) {
		if (buf[off] != (char)(((off >> 12) & 0x7f) | 1)) {
			printf("migrate failed!\n");
			break;
		}
	}

	munmap(buf, size);

	return 0;
}
