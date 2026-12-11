#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#include <sys/mman.h>

#define HOT_SIZE	(128UL * 1024 * 1024)
#define HOT_PAGE_NR	(HOT_SIZE / 4096UL)
#define COLD_SIZE	(1UL * 1024 * 1024)
#define HOT_FILE	"hot.bin"
#define COLD_FILE	"cold.bin"

int main(int argc, char *argv[])
{
	int memcg_id, memcg_nr;
	int hfd, cfd;
	unsigned char *hbuf;
	unsigned char cbuf[4096];
	volatile unsigned char tmp;
	sigset_t set;
	int sig;
	size_t i;

	if (argc != 3) {
		printf("Usage: %s <memcg_id> <memcg_nr>\n", argv[0]);
		return -EINVAL;
	}

	memcg_id = atoi(argv[1]);
	memcg_nr = atoi(argv[2]);

	sigemptyset(&set);
	sigaddset(&set, SIGUSR1);
	if (sigprocmask(SIG_BLOCK, &set, NULL) < 0) {
		printf("set sigprocmask failed!");
		return -EINVAL;
	}

	hfd = open(HOT_FILE, O_RDONLY);
	if (hfd < 0) {
		printf("Open file %s failed!", HOT_FILE);
		goto open_hot_fail;
	}

	cfd = open(COLD_FILE, O_RDONLY);
	if (cfd < 0) {
		printf("Open file %s failed!", COLD_FILE);
		goto open_cold_fail;
	}

	hbuf = mmap(NULL, HOT_SIZE, PROT_READ, MAP_SHARED, hfd, 0);
	if (hbuf == MAP_FAILED) {
		printf("mmap hot file failed!");
		goto mmap_hot_fail;
	}
	madvise(hbuf, HOT_SIZE, MADV_RANDOM);
	/* one memcg charge 1M hot memory */
	for (i = memcg_id; i < HOT_PAGE_NR; i += memcg_nr)
		tmp = hbuf[i * 4096];
	madvise(hbuf, HOT_SIZE, MADV_NORMAL);

	/* one memcg charge 1M cold memory */
	for (i = 0; i < COLD_SIZE; i += sizeof(cbuf))
		pread(cfd, cbuf, sizeof(cbuf), memcg_id * COLD_SIZE + i);

	sigwait(&set, &sig);
	/* pagefault all hot memory to page table */
	for (i = 0; i < HOT_PAGE_NR; i++)
		tmp = hbuf[i * 4096];
	pause();

	munmap(hbuf, HOT_SIZE);
mmap_hot_fail:
	close(hfd);
open_hot_fail:
	close(cfd);
open_cold_fail:
	return 0;
}
