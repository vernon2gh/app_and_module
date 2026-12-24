// SPDX-License-Identifier: GPL-2.0
#define pr_fmt(fmt) "gup: " fmt

#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/mm.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/pid.h>
#include <linux/sched/mm.h>
#include <linux/sched/task.h>
#include <linux/string.h>

/*
 * Only 2 module parameters:
 *   demo_entry=<name>
 *   anon=<pid>,<start>-<end>
 */
static char *demo_entry = "get_user_pages";
module_param(demo_entry, charp, 0444);

static char *anon;
module_param(anon, charp, 0444);

enum demo_entry {
	DEMO_GET_USER_PAGES,
	DEMO_GET_USER_PAGES_REMOTE,
	DEMO_PIN_USER_PAGES,
	DEMO_PIN_USER_PAGES_REMOTE,
	DEMO_ENTRY_MAX,
};

static char *string[DEMO_ENTRY_MAX] = {
	"get_user_pages",
	"get_user_pages_remote",
	"pin_user_pages",
	"pin_user_pages_remote",
};

static struct proc_dir_entry *gup_proc;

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

/*
 * For small folios, _refcount keeps normal refs in the low 10 bits
 * and GUP pin count in the upper bits (GUP_PIN_COUNTING_BIAS = 1 << 10).
 */
static int test_get_user_pages(unsigned long start, unsigned long end)
{
	struct page *page = NULL;
	int ref, pin;
	long got;

	if (end <= start)
		return -EINVAL;

	mmap_read_lock(current->mm);
	got = get_user_pages(start, 1, FOLL_WRITE, &page);
	mmap_read_unlock(current->mm);
	if (got <= 0)
		return -EINVAL;

	ref = folio_ref_count(page_folio(page));
	pin = ref / GUP_PIN_COUNTING_BIAS;
	ref %= GUP_PIN_COUNTING_BIAS;
	put_page(page);

	pr_info("%s: pid=%d, addr=0x%lx, ref=%d, pin=%d\n",
		__func__, current->pid, start, ref, pin);

	return 0;
}

static int test_get_user_pages_remote(int anon_pid, unsigned long start,
				      unsigned long end)
{
	struct page *page = NULL;
	struct mm_struct *mm;
	int ref, pin;
	long got;

	if (anon_pid <= 0 || end <= start) {
		pr_info("Invalid module parameters.\n");
		return -EINVAL;
	}

	mm = get_mm(anon_pid);
	if (!mm)
		return -ESRCH;

	mmap_read_lock(mm);
	got = get_user_pages_remote(mm, start, 1, FOLL_WRITE, &page, NULL);
	mmap_read_unlock(mm);
	mmput(mm);
	if (got <= 0)
		return -EINVAL;

	ref = folio_ref_count(page_folio(page));
	pin = ref / GUP_PIN_COUNTING_BIAS;
	ref %= GUP_PIN_COUNTING_BIAS;
	put_page(page);

	pr_info("%s: pid=%d, addr=0x%lx, ref=%d, pin=%d\n",
		__func__, anon_pid, start, ref, pin);

	return 0;
}

static int test_pin_user_pages(unsigned long start, unsigned long end)
{
	struct page *page = NULL;
	int ref, pin;
	long got;

	if (end <= start)
		return -EINVAL;

	mmap_read_lock(current->mm);
	got = pin_user_pages(start, 1, FOLL_WRITE, &page);
	mmap_read_unlock(current->mm);
	if (got <= 0)
		return -EINVAL;

	ref = folio_ref_count(page_folio(page));
	pin = ref / GUP_PIN_COUNTING_BIAS;
	ref %= GUP_PIN_COUNTING_BIAS;
	unpin_user_page(page);

	pr_info("%s: pid=%d, addr=0x%lx, ref=%d, pin=%d\n",
		__func__, current->pid, start, ref, pin);

	return 0;
}

static int test_pin_user_pages_remote(int anon_pid, unsigned long start,
				      unsigned long end)
{
	struct page *page = NULL;
	struct mm_struct *mm;
	int ref, pin;
	long got;

	if (anon_pid <= 0 || end <= start) {
		pr_info("Invalid module parameters.\n");
		return -EINVAL;
	}

	mm = get_mm(anon_pid);
	if (!mm)
		return -ESRCH;

	mmap_read_lock(mm);
	got = pin_user_pages_remote(mm, start, 1, FOLL_WRITE, &page, NULL);
	mmap_read_unlock(mm);
	mmput(mm);
	if (got <= 0)
		return -EINVAL;

	ref = folio_ref_count(page_folio(page));
	pin = ref / GUP_PIN_COUNTING_BIAS;
	ref %= GUP_PIN_COUNTING_BIAS;
	unpin_user_page(page);

	pr_info("%s: pid=%d, addr=0x%lx, ref=%d, pin=%d\n",
		__func__, anon_pid, start, ref, pin);

	return 0;
}

static ssize_t gup_proc_write(struct file *filp, const char __user *ubuf,
			      size_t len, loff_t *ppos)
{
	unsigned long start = 0, end = 0;
	char buf[128];
	int pid = 0;

	if (!len || len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = '\0';

	if (parse_anon_param(buf, &pid, &start, &end))
		return -EINVAL;

	switch (test_demo_entry(demo_entry)) {
	case DEMO_GET_USER_PAGES:
		test_get_user_pages(start, end);
		break;
	case DEMO_PIN_USER_PAGES:
		test_pin_user_pages(start, end);
		break;
	default:
		return -EINVAL;
	}

	return len;
}

static const struct proc_ops gup_proc_ops = {
	.proc_write = gup_proc_write,
};

static int __init gup_init(void)
{
	unsigned long anon_start = 0, anon_end = 0;
	int anon_pid = 0;
	int entry;

	entry = test_demo_entry(demo_entry);
	if (entry < 0)
		return entry;

	parse_anon_param(anon, &anon_pid, &anon_start, &anon_end);

	switch (entry) {
	case DEMO_GET_USER_PAGES:
	case DEMO_PIN_USER_PAGES:
		gup_proc = proc_create("gup", 0666, NULL, &gup_proc_ops);
		return gup_proc ? 0 : -ENOMEM;
	case DEMO_GET_USER_PAGES_REMOTE:
		return test_get_user_pages_remote(anon_pid, anon_start, anon_end);
	case DEMO_PIN_USER_PAGES_REMOTE:
		return test_pin_user_pages_remote(anon_pid, anon_start, anon_end);
	default:
		return -EINVAL;
	}
}

static void __exit gup_exit(void)
{
	if (gup_proc)
		proc_remove(gup_proc);
}

module_init(gup_init);
module_exit(gup_exit);

MODULE_AUTHOR("Vernon Yang <vernon2gm@gmail.com>");
MODULE_DESCRIPTION("GUP (get/pin user pages) Demo Module");
MODULE_LICENSE("GPL");
