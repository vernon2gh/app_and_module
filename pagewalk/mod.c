// SPDX-License-Identifier: GPL-2.0
#define pr_fmt(fmt) "pagewalk: " fmt

#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/mm.h>
#include <linux/pagewalk.h>
#include <linux/rmap.h>
#include <linux/pagemap.h>
#include <linux/fs.h>
#include <linux/pid.h>
#include <linux/sched/mm.h>
#include <linux/sched/task.h>
#include <linux/string.h>

/*
 * Only 3 module parameters:
 *   demo_entry=<name>
 *   anon=<pid>,<start>-<end>
 *   file=<path>[,<pid>,<start>-<end>]
 */
static char *demo_entry = "walk_page_range";
module_param(demo_entry, charp, 0444);

static char *anon;
module_param(anon, charp, 0444);

static char *file;
module_param(file, charp, 0444);

enum demo_entry {
	DEMO_WALK_PAGE_RANGE,
	DEMO_RMAP_WALK,
	DEMO_ENTRY_MAX,
};

static char *string[DEMO_ENTRY_MAX] = {
	"walk_page_range",
	"rmap_walk",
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

static int parse_file_param(const char *param, char *file_name, size_t len,
			    int *file_pid, unsigned long *file_start,
			    unsigned long *file_end)
{
	char buf[128], *p = buf, *tok, *dash;

	if (!param || !*param)
		return 0;

	strscpy(buf, param, sizeof(buf));
	tok = strsep(&p, ",");
	strscpy(file_name, (tok && *tok) ? tok : "/root/testfile", len);

	tok = strsep(&p, ",");
	if (tok && *tok) {
		if (kstrtoint(tok, 0, file_pid) || *file_pid <= 0)
			return -EINVAL;
		tok = strsep(&p, ",");
		if (!tok)
			return -EINVAL;
		dash = strchr(tok, '-');
		if (!dash)
			return -EINVAL;
		*dash = '\0';
		if (kstrtoul(tok, 0, file_start) ||
		    kstrtoul(dash + 1, 0, file_end) ||
		    *file_end <= *file_start)
			return -EINVAL;
	}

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

struct walk_stat {
	unsigned long pmd_nr;
	unsigned long pte_none_nr;
	unsigned long pte_present_nr;
	unsigned long pte_nonpresent_nr;
	unsigned long pte_young_nr;
	unsigned long pte_dirty_nr;
	unsigned long pte_write_nr;
	unsigned long hole_nr;
};

static int demo_pmd_entry(pmd_t *pmd, unsigned long addr,
			  unsigned long next, struct mm_walk *walk)
{
	struct walk_stat *stat = walk->private;

	stat->pmd_nr++;

	return 0;
}

static int demo_pte_entry(pte_t *pte, unsigned long addr,
			  unsigned long next, struct mm_walk *walk)
{
	struct walk_stat *stat = walk->private;
	pte_t ptent = ptep_get(pte);

	if (pte_none(ptent)) {
		stat->pte_none_nr++;
	} else if (pte_present(ptent)) {
		stat->pte_present_nr++;
		if (pte_young(ptent))
			stat->pte_young_nr++;
		if (pte_dirty(ptent))
			stat->pte_dirty_nr++;
		if (pte_write(ptent))
			stat->pte_write_nr++;
	} else {
		stat->pte_nonpresent_nr++;
	}

	return 0;
}

static int demo_pte_hole(unsigned long addr, unsigned long next,
			 int depth, struct mm_walk *walk)
{
	struct walk_stat *stat = walk->private;

	stat->hole_nr++;

	return 0;
}

static const struct mm_walk_ops demo_walk_ops = {
	.pmd_entry = demo_pmd_entry,
	.pte_entry = demo_pte_entry,
	.pte_hole = demo_pte_hole,
};

static int test_walk_page_range(int file_pid, unsigned long file_start,
				unsigned long file_end, int anon_pid,
				unsigned long anon_start,
				unsigned long anon_end)
{
	struct walk_stat stat = {};
	struct mm_struct *mm;
	int pid;
	unsigned long start;
	unsigned long end;

	if (file_pid > 0) {
		pid = file_pid;
		start = file_start;
		end = file_end;
	} else if (anon_pid > 0) {
		pid = anon_pid;
		start = anon_start;
		end = anon_end;
	} else {
		pr_info("Invalid module parameters.\n");
		return -EINVAL;
	}

	mm = get_mm(pid);
	if (!mm)
		return -ESRCH;

	mmap_read_lock(mm);
	walk_page_range(mm, start, end, &demo_walk_ops, &stat);
	mmap_read_unlock(mm);

	mmput(mm);

	pr_info("%s: type=%s, pid=%d, range=0x%lx-0x%lx\n",
		__func__, file_pid > 0 ? "file" : "anon", pid, start, end);
	pr_info("%s: pmd=%lu, pte_none=%lu, pte_present=%lu, pte_young=%lu, "
		"pte_dirty=%lu, pte_write=%lu, pte_nonpresent=%lu, hole=%lu\n",
		__func__, stat.pmd_nr, stat.pte_none_nr, stat.pte_present_nr,
		stat.pte_young_nr, stat.pte_dirty_nr, stat.pte_write_nr,
		stat.pte_nonpresent_nr, stat.hole_nr);

	return 0;
}

static bool demo_rmap_one(struct folio *folio, struct vm_area_struct *vma,
			  unsigned long addr, void *arg)
{
	unsigned long *vma_nr = arg;

	(*vma_nr)++;

	return true;
}

static int test_rmap_walk(const char *file_name, int anon_pid,
			  unsigned long anon_start, unsigned long anon_end)
{
	struct file *filp;
	struct mm_struct *mm;
	struct folio *folio = NULL;
	struct page  *page  = NULL;
	unsigned long vma_nr = 0;
	struct rmap_walk_control rwc = {
		.arg = &vma_nr,
		.rmap_one = demo_rmap_one,
		.anon_lock = folio_lock_anon_vma_read,
	};

	if (file_name && *file_name) {
		filp = filp_open(file_name, O_RDONLY, 0);
		if (IS_ERR(filp))
			return PTR_ERR(filp);

		folio = filemap_get_folio(filp->f_mapping, 0);
		if (IS_ERR(folio))
			goto out;
	} else if (anon_pid > 0) {
		long got;

		mm = get_mm(anon_pid);
		if (!mm)
			return -ESRCH;

		mmap_read_lock(mm);
		got = get_user_pages_remote(mm, anon_start, 1, 0, &page, NULL);
		mmap_read_unlock(mm);
		if (got <= 0)
			goto out;

		folio = page_folio(page);
	} else {
		pr_info("Invalid module parameters.\n");
		return -EINVAL;
	}

	folio_lock(folio);
	rmap_walk(folio, &rwc);
	folio_unlock(folio);

	pr_info("%s: type=%s, folio nr_pages=%lu, mapcount=%d, rmap vma_nr=%lu\n",
		__func__, folio_test_anon(folio) ? "anon" : "file",
		folio_nr_pages(folio), folio_mapcount(folio), vma_nr);

out:
	if (file_name && *file_name) {
		if (!IS_ERR_OR_NULL(folio))
			folio_put(folio);
		filp_close(filp, NULL);
	} else if (anon_pid > 0) {
		if (page)
			put_page(page);
		mmput(mm);
	}

	return 0;
}

static int __init pagewalk_init(void)
{
	unsigned long file_start = 0, file_end = 0;
	unsigned long anon_start = 0, anon_end = 0;
	int file_pid = 0, anon_pid = 0;
	char file_name[128] = "";
	int entry;

	entry = test_demo_entry(demo_entry);
	if (entry < 0)
		return entry;

	parse_anon_param(anon, &anon_pid, &anon_start, &anon_end);
	parse_file_param(file, file_name, sizeof(file_name),
			 &file_pid, &file_start, &file_end);

	switch (entry) {
	case DEMO_WALK_PAGE_RANGE:
		return test_walk_page_range(file_pid, file_start, file_end,
					    anon_pid, anon_start, anon_end);
	case DEMO_RMAP_WALK:
		return test_rmap_walk(file_name, anon_pid, anon_start, anon_end);
	default:
		return -EINVAL;
	}
}

static void __exit pagewalk_exit(void)
{
}

module_init(pagewalk_init);
module_exit(pagewalk_exit);

MODULE_AUTHOR("Vernon Yang <vernon2gm@gmail.com>");
MODULE_DESCRIPTION("Page Table Walk and RMAP Walk Demo Module");
MODULE_LICENSE("GPL");
