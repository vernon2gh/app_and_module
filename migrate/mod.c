// SPDX-License-Identifier: GPL-2.0
#define pr_fmt(fmt) "migrate: " fmt

#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/mm.h>
#include <linux/migrate.h>
#include <linux/highmem.h>
#include <linux/slab.h>
#include <linux/pid.h>
#include <linux/sched/mm.h>
#include <linux/sched/task.h>
#include <linux/string.h>

/*
 * Only 2 module parameters:
 *   demo_entry=<name>
 *   anon=<pid>,<start>-<end>
 */
static char *demo_entry = "migrate_vma";
module_param(demo_entry, charp, 0444);

static char *anon;
module_param(anon, charp, 0444);

enum demo_entry {
	DEMO_MIGRATE_VMA,
	DEMO_ENTRY_MAX,
};

static char *string[DEMO_ENTRY_MAX] = {
	"migrate_vma",
};

static int parse_anon_param(const char *param, int *anon_pid,
			    unsigned long *anon_start, unsigned long *anon_end)
{
	char buf[128], *p = buf, *tok, *dash;

	if (!param || !*param)
		return 0;

	strscpy(buf, param, sizeof(buf));
	tok = strsep(&p, ",");
	if (!tok || kstrtoint(tok, 0, anon_pid) || *anon_pid <= 0)
		return -EINVAL;

	tok = strsep(&p, ",");
	if (!tok)
		return -EINVAL;

	dash = strchr(tok, '-');
	if (!dash)
		return -EINVAL;

	*dash = '\0';
	if (kstrtoul(tok, 0, anon_start) ||
	    kstrtoul(dash + 1, 0, anon_end) ||
	    *anon_end <= *anon_start)
		return -EINVAL;

	return 0;
}

static enum demo_entry test_demo_entry(char *entry)
{
	int i;

	if (!entry)
		return 0;

	for (i = 0; i < DEMO_ENTRY_MAX; i++) {
		if (!strcmp(entry, string[i]))
			return i;
	}

	pr_info("Don't look for right demo entry.\n");
	return -EINVAL;
}

static struct mm_struct *get_mm(int pid_nr)
{
	struct pid *pid;
	struct task_struct *task;
	struct mm_struct *mm;

	if (pid_nr <= 0)
		return NULL;

	pid = find_get_pid(pid_nr);
	if (!pid)
		return NULL;

	task = get_pid_task(pid, PIDTYPE_PID);
	if (!task) {
		put_pid(pid);
		return NULL;
	}

	mm = get_task_mm(task);

	put_task_struct(task);
	put_pid(pid);

	return mm;
}

static int test_migrate_vma(int anon_pid, unsigned long anon_start,
			    unsigned long anon_end)
{
	unsigned long *src_pfns, *dst_pfns;
	struct migrate_vma args = {};
	struct vm_area_struct *vma;
	struct mm_struct *mm;
	unsigned long migrated = 0;
	unsigned long nr_pages, i;
	int ret;

	if (anon_pid <= 0 || anon_end <= anon_start) {
		pr_info("Invalid module parameters.\n");
		return -EINVAL;
	}

	mm = get_mm(anon_pid);
	if (!mm)
		return -ESRCH;

	nr_pages = (anon_end - anon_start) >> PAGE_SHIFT;
	src_pfns = kvcalloc(nr_pages, sizeof(unsigned long), GFP_KERNEL);
	dst_pfns = kvcalloc(nr_pages, sizeof(unsigned long), GFP_KERNEL);
	if (!src_pfns || !dst_pfns) {
		ret = -ENOMEM;
		goto out_free;
	}

	mmap_read_lock(mm);
	vma = find_vma(mm, anon_start);
	if (!vma || anon_start < vma->vm_start || anon_end > vma->vm_end) {
		ret = -EINVAL;
		goto out_unlock;
	}

	args.vma = vma;
	args.start = anon_start;
	args.end = anon_end;
	args.src = src_pfns;
	args.dst = dst_pfns;
	args.flags = MIGRATE_VMA_SELECT_SYSTEM;

	ret = migrate_vma_setup(&args); /* 收集源页、加锁、解除页表映射 */
	if (ret)
		goto out_unlock;

	/* 将源页内容复制到目标页 */
	for (i = 0; i < nr_pages; i++) {
		struct page *spage = migrate_pfn_to_page(args.src[i]);
		struct folio *dfolio;

		if (!spage || !(args.src[i] & MIGRATE_PFN_MIGRATE))
			continue;

		dfolio = folio_alloc(GFP_HIGHUSER_MOVABLE, 0);
		if (!dfolio)
			continue;

		folio_lock(dfolio);
		folio_copy(dfolio, page_folio(spage));
		args.dst[i] = migrate_pfn(folio_pfn(dfolio));
	}

	migrate_vma_pages(&args);	/* 迁移 folio 元数据 */

	/* just for testing */
	for (i = 0; i < nr_pages; i++) {
		struct page *spage = migrate_pfn_to_page(args.src[i]);
		struct page *dpage = migrate_pfn_to_page(args.dst[i]);

		if (!spage || !dpage || !(args.src[i] & MIGRATE_PFN_MIGRATE))
			continue;
		migrated++;
	}

	migrate_vma_finalize(&args);	/* 恢复页表映射、放回 LRU、解锁释放 */

	pr_info("%s: pid=%d, range=0x%lx-0x%lx, npages=%lu, migrated=%lu\n",
		__func__, anon_pid, anon_start, anon_end, nr_pages, migrated);

out_unlock:
	mmap_read_unlock(mm);
out_free:
	kvfree(dst_pfns);
	kvfree(src_pfns);
	mmput(mm);

	return ret;
}

static int __init migrate_init(void)
{
	unsigned long anon_start = 0, anon_end = 0;
	int anon_pid = 0;
	int entry;

	entry = test_demo_entry(demo_entry);
	if (entry < 0)
		return entry;

	parse_anon_param(anon, &anon_pid, &anon_start, &anon_end);

	switch (entry) {
	case DEMO_MIGRATE_VMA:
		return test_migrate_vma(anon_pid, anon_start, anon_end);
	default:
		return -EINVAL;
	}
}

static void __exit migrate_exit(void)
{
}

module_init(migrate_init);
module_exit(migrate_exit);

MODULE_AUTHOR("Vernon Yang <vernon2gm@gmail.com>");
MODULE_DESCRIPTION("Page Migration Demo Module");
MODULE_LICENSE("GPL");
