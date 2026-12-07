#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <sys/mman.h>

#define HUGEPAGE_SIZE	(2UL * 1024 * 1024)
#define HUGETLBFS_FILE	"/dev/hugepages/testfile"

enum demo_entry {
	DEMO_FILE,
	DEMO_ANON,
	DEMO_ENTRY_MAX,
};

static char *string[DEMO_ENTRY_MAX] = {
	"file",
	"anon",
};

static enum demo_entry test_demo_entry(char *entry)
{
	int i;

	if (!entry)
		return 0;

	for (i = 0; i < DEMO_ENTRY_MAX; i++) {
		if (!strncmp(entry, string[i], strlen(entry)))
			return i;
	}

	printf("Don't look for right demo entry.\n");
	return -EINVAL;
}

static void sig_handler(int sig)
{
	(void)sig;
}

static void hugetlb_file(void)
{
	char *buf;
	int fd;

	fd = open(HUGETLBFS_FILE, O_CREAT | O_RDWR, 0600);
	buf = mmap(NULL, HUGEPAGE_SIZE, PROT_READ | PROT_WRITE,
		   MAP_SHARED, fd, 0);
	if (buf == MAP_FAILED) {
		printf("allocate buf failed.\n");
		goto out;
	}

	buf[0] = 't';
	pause();

	munmap(buf, HUGEPAGE_SIZE);
out:
	close(fd);
	unlink(HUGETLBFS_FILE);
}

static void hugetlb_anon(void)
{
	char *buf;

	buf = mmap(NULL, HUGEPAGE_SIZE, PROT_READ | PROT_WRITE,
		   MAP_PRIVATE | MAP_ANONYMOUS | MAP_HUGETLB, -1, 0);
	if (buf == MAP_FAILED) {
		printf("allocate buf failed.\n");
		return;
	}

	buf[0] = 't';
	pause();

	munmap(buf, HUGEPAGE_SIZE);
}

int main(int argc, char *argv[])
{
	signal(SIGINT, sig_handler);

	switch (test_demo_entry(argv[1])) {
		default:
		case DEMO_FILE:
			hugetlb_file();
			break;
		case DEMO_ANON:
			hugetlb_anon();
			break;
	}

	return 0;
}
