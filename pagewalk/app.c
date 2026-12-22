#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/stat.h>

static void sig_handler(int sig)
{
	(void)sig;
}

int main(int argc, char *argv[])
{
	unsigned long size, off;
	char *buf, *fbuf;
	struct stat st;
	volatile char tmp;
	int fd;

	if (argc < 3) {
		printf("Usage: %s <size_in_MB> <file_path>\n", argv[0]);
		return -EINVAL;
	}

	signal(SIGINT, sig_handler);
	signal(SIGTERM, sig_handler);

	size = strtoul(argv[1], NULL, 10) * 1024UL * 1024UL;
	buf = mmap(NULL, size, PROT_READ | PROT_WRITE,
		   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	madvise(buf, size, MADV_NOHUGEPAGE);
	for (off = 0; off < size / 4; off += 4096)
		buf[off] = (char)(((off >> 12) & 0x7f) | 1);

	fd = open(argv[2], O_RDONLY);
	fstat(fd, &st);
	fbuf = mmap(NULL, st.st_size, PROT_READ, MAP_SHARED, fd, 0);
	for (off = 0; off < st.st_size / 4; off += 4096)
		tmp = fbuf[off];

	pause();

	munmap(fbuf, st.st_size);
	munmap(buf, size);
	close(fd);

	return 0;
}
