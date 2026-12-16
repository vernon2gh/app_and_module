// SPDX-License-Identifier: GPL-2.0
#define pr_fmt(fmt) "reclaim: " fmt

#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/mm.h>
#include <linux/mm_inline.h>
#include <linux/page_idle.h>
#include <linux/swap.h>
#include <linux/gfp.h>
#include <linux/slab.h>
#include <linux/fs.h>
#include <linux/pagemap.h>
#include <linux/folio_batch.h>
#include <linux/memcontrol.h>
#include <linux/sched/mm.h>
#include <linux/sched/task.h>
#include <linux/pid.h>
#include <linux/vmstat.h>
#include <linux/mmzone.h>
#include <linux/string.h>

/*
 * Only 3 module parameters:
 *   demo_entry=<name>
 *   anon=[memcg|node,]<nr_pages>[,<pid>,<start>-<end>]
 *   file=[memcg|node,]<nr_pages>[,<path>]
 */
static char *demo_entry = "shrink_all_memory";
module_param(demo_entry, charp, 0444);

static char *anon;
module_param(anon, charp, 0444);

static char *file;
module_param(file, charp, 0444);

enum demo_entry {
	DEMO_SHRINK_ALL_MEMORY,
	DEMO_USER_PROACTIVE_RECLAIM,
	DEMO_TRY_TO_FREE_MEM_CGROUP_PAGES,
	DEMO_TRY_TO_FREE_PAGES,
	DEMO_FOLIO_ISOLATE_PUTBACK_LRU,
	DEMO_RECLAIM_PAGES,
	DEMO_RECLAIM_CLEAN_PAGES_FROM_LIST,
	DEMO_ENTRY_MAX,
};

static char *string[DEMO_ENTRY_MAX] = {
	"shrink_all_memory",
	"user_proactive_reclaim",
	"try_to_free_mem_cgroup_pages",
	"try_to_free_pages",
	"folio_isolate_putback_lru",
	"reclaim_pages",
	"reclaim_clean_pages_from_list",
};

static int parse_anon_param(const char *param, bool *use_node,
			    unsigned long *anon_nr, int *anon_pid,
			    unsigned long *anon_start, unsigned long *anon_end)
{
	char buf[128], *p = buf, *tok, *dash;

	if (!param || !*param)
		return 0;

	strscpy(buf, param, sizeof(buf));
	tok = strsep(&p, ",");
	if (!strcmp(tok, "node")) {
		*use_node = true;
		tok = strsep(&p, ",");
	} else if (!strcmp(tok, "memcg")) {
		tok = strsep(&p, ",");
	}

	if (!tok || kstrtoul(tok, 0, anon_nr) || !*anon_nr)
		return -EINVAL;

	tok = strsep(&p, ",");
	if (tok && *tok) {
		if (kstrtoint(tok, 0, anon_pid) || *anon_pid <= 0)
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
	}

	return 0;
}

static int parse_file_param(const char *param, bool *use_node,
			    unsigned long *file_nr, char *file_name, size_t len)
{
	char buf[128], *p = buf, *tok;

	if (!param || !*param)
		return 0;

	strscpy(buf, param, sizeof(buf));
	tok = strsep(&p, ",");
	if (!strcmp(tok, "node")) {
		*use_node = true;
		tok = strsep(&p, ",");
	} else if (!strcmp(tok, "memcg")) {
		tok = strsep(&p, ",");
	}

	if (!tok || kstrtoul(tok, 0, file_nr) || !*file_nr)
		return -EINVAL;

	tok = strsep(&p, ",");
	strscpy(file_name, (tok && *tok) ? tok : "/root/testfile", len);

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

static long isolate_file_folios(const char *file_name, unsigned long max_pages,
				struct list_head *folio_list,
				struct zone **zone_filter)
{
	struct folio_batch fbatch;
	pgoff_t index = 0, end;
	struct file *filp;
	long page_nr = 0;
	unsigned int i;

	filp = filp_open(file_name, O_RDONLY, 0);
	if (IS_ERR(filp))
		return PTR_ERR(filp);

	end = i_size_read(file_inode(filp)) >> PAGE_SHIFT;
	if (!end) {
		filp_close(filp, NULL);
		return -EINVAL;
	}

	lru_add_drain_all();
	folio_batch_init(&fbatch);

	while (page_nr < max_pages) {
		if (!filemap_get_folios(filp->f_mapping, &index, end - 1, &fbatch))
			break;

		for (i = 0; i < folio_batch_count(&fbatch); i++) {
			struct folio *folio = fbatch.folios[i];

			if (!folio_test_lru(folio) || !folio_is_file_lru(folio) ||
			    folio_test_dirty(folio) || folio_test_writeback(folio) ||
			    folio_test_unevictable(folio) || folio_test_hugetlb(folio))
				continue;

			if (zone_filter) {
				if (!*zone_filter)
					*zone_filter = folio_zone(folio);
				else if (folio_zone(folio) != *zone_filter)
					continue;
			}

			folio_clear_referenced(folio);
			folio_test_clear_young(folio);
			if (!folio_isolate_lru(folio))
				continue;

			list_add(&folio->lru, folio_list);

			page_nr += folio_nr_pages(folio);
			if (page_nr >= max_pages)
				break;
		}

		folio_batch_release(&fbatch);
	}

	filp_close(filp, NULL);

	return page_nr;
}

static long isolate_anon_folios(int anon_pid, unsigned long anon_start,
				unsigned long anon_end, unsigned long max_pages,
				struct list_head *folio_list,
				struct zone **zone_filter)
{
	unsigned long addr = anon_start;
	struct mm_struct *mm;
	long page_nr = 0;

	if (anon_pid <= 0 || anon_end <= anon_start)
		return -EINVAL;

	mm = get_mm(anon_pid);
	if (!mm)
		return -ESRCH;

	lru_add_drain_all();

	while (page_nr < max_pages) {
		struct folio *folio;
		struct page *page;
		unsigned long nr;
		long got;

		if (addr >= anon_end)
			break;

		mmap_read_lock(mm);
		got = get_user_pages_remote(mm, addr, 1, 0, &page, NULL);
		mmap_read_unlock(mm);
		if (got <= 0)
			break;

		folio = page_folio(page);
		nr = folio_nr_pages(folio);
		addr += nr * PAGE_SIZE;

		if (!folio_test_lru(folio) || !folio_test_anon(folio) ||
		    folio_is_file_lru(folio) || folio_test_unevictable(folio) ||
		    folio_test_hugetlb(folio))
			goto next;

		if (zone_filter) {
			if (!*zone_filter)
				*zone_filter = folio_zone(folio);
			else if (folio_zone(folio) != *zone_filter)
				goto next;
		}

		folio_clear_referenced(folio);
		folio_test_clear_young(folio);
		if (!folio_isolate_lru(folio))
			goto next;

		list_add(&folio->lru, folio_list);
		page_nr += nr;
next:
		put_page(page);
	}

	mmput(mm);

	return page_nr;
}

static int test_shrink_all_memory(unsigned long nr_to_reclaim)
{
	unsigned long reclaimed = shrink_all_memory(nr_to_reclaim);

	pr_info("%s: nr_to_reclaim=%lu, reclaimed=%lu\n",
		__func__, nr_to_reclaim, reclaimed);
	return 0;
}

static int test_user_proactive_reclaim(unsigned long anon_nr,
				       unsigned long file_nr, bool use_node)
{
	unsigned long bytes = (anon_nr + file_nr) * PAGE_SIZE;
	const char *swap_opt = anon_nr ? (!file_nr ? "max" : "100") : "0";
	char buf[64];
	int ret;

	snprintf(buf, sizeof(buf), "%lu swappiness=%s", bytes, swap_opt);

	if (use_node) {
		ret = user_proactive_reclaim(buf, NULL, NODE_DATA(numa_node_id()));
		pr_info("%s: nid=%d, bytes=%lu, swappiness=%s, ret=%d\n",
			__func__, numa_node_id(), bytes, swap_opt, ret);
	} else {
		struct mem_cgroup *memcg = get_mem_cgroup_from_mm(current->mm);
		if (!memcg)
			return -EINVAL;

		ret = user_proactive_reclaim(buf, memcg, NULL);
		pr_info("%s: cgroup_id=%llu, bytes=%lu, swappiness=%s, ret=%d\n",
			__func__, mem_cgroup_id(memcg), bytes, swap_opt, ret);

		mem_cgroup_put(memcg);
	}

	return ret;
}

static int test_try_to_free_mem_cgroup_pages(unsigned long anon_nr,
					     unsigned long file_nr)
{
	int swappiness = anon_nr && !file_nr ? SWAPPINESS_ANON_ONLY : 100;
	unsigned long nr_to_reclaim = anon_nr + file_nr;
	unsigned long reclaimed;
	struct mem_cgroup *memcg;

	memcg = get_mem_cgroup_from_mm(current->mm);
	if (!memcg)
		return -EINVAL;

	if (anon_nr)
		reclaimed = try_to_free_mem_cgroup_pages(memcg, nr_to_reclaim, GFP_KERNEL,
			    MEMCG_RECLAIM_MAY_SWAP | MEMCG_RECLAIM_PROACTIVE, &swappiness);
	else
		reclaimed = try_to_free_mem_cgroup_pages(memcg, nr_to_reclaim, GFP_KERNEL, 0, NULL);

	pr_info("%s: cgroup_id=%llu, nr_to_reclaim=%lu, reclaimed=%lu\n",
		__func__, mem_cgroup_id(memcg), nr_to_reclaim, reclaimed);

	mem_cgroup_put(memcg);

	return 0;
}

static int test_try_to_free_pages(unsigned long nr_to_reclaim)
{
	struct zonelist *zonelist = node_zonelist(numa_node_id(), GFP_KERNEL);
	unsigned long reclaimed = 0;

	while (reclaimed < nr_to_reclaim) {
		unsigned int noreclaim_flag;
		unsigned long pages_nr;

		fs_reclaim_acquire(GFP_KERNEL);
		noreclaim_flag = memalloc_noreclaim_save();
		pages_nr = try_to_free_pages(zonelist, 0, GFP_KERNEL, NULL);
		memalloc_noreclaim_restore(noreclaim_flag);
		fs_reclaim_release(GFP_KERNEL);

		if (!pages_nr)
			break;

		reclaimed += pages_nr;
	}

	pr_info("%s: nr_to_reclaim=%lu, reclaimed=%lu\n",
		__func__, nr_to_reclaim, reclaimed);

	return 0;
}

static void check_isolate_putback(struct folio *folio)
{
	bool lru0, lru1, lru2;
	int ref0, ref1, ref2;

	lru0 = folio_test_lru(folio);
	ref0 = folio_ref_count(folio);

	if (folio_isolate_lru(folio)) {
		lru1 = folio_test_lru(folio);
		ref1 = folio_ref_count(folio);
		folio_putback_lru(folio);
		lru_add_drain_all();
	} else {
		lru1 = folio_test_lru(folio);
		ref1 = folio_ref_count(folio);
	}
	lru2 = folio_test_lru(folio);
	ref2 = folio_ref_count(folio);

	pr_info("%s: lru[%d->%d->%d], ref[%d->%d->%d]\n",
		__func__, lru0, lru1, lru2, ref0, ref1, ref2);
}

static int test_folio_isolate_putback_lru(const char *file_name, int anon_pid,
					  unsigned long anon_start,
					  unsigned long anon_end)
{
	if (file_name && *file_name) {
		struct folio_batch fbatch;
		pgoff_t index = 0, end;
		struct file *filp;

		filp = filp_open(file_name, O_RDONLY, 0);
		if (IS_ERR(filp))
			return PTR_ERR(filp);

		end = i_size_read(file_inode(filp)) >> PAGE_SHIFT;
		lru_add_drain_all();
		folio_batch_init(&fbatch);

		filemap_get_folios(filp->f_mapping, &index, end - 1, &fbatch);
		check_isolate_putback(fbatch.folios[0]);

		folio_batch_release(&fbatch);
		filp_close(filp, NULL);
	}

	if (anon_pid > 0 && anon_end > anon_start) {
		struct mm_struct *mm;
		struct page *page;

		mm = get_mm(anon_pid);
		if (!mm)
			return -ESRCH;

		lru_add_drain_all();
		mmap_read_lock(mm);
		get_user_pages_remote(mm, anon_start, 1, 0, &page, NULL);
		mmap_read_unlock(mm);

		check_isolate_putback(page_folio(page));

		put_page(page);
		mmput(mm);
	}

	return 0;
}

static int test_reclaim_pages(const char *file_name, unsigned long file_nr,
			      int anon_pid, unsigned long anon_start,
			      unsigned long anon_end, unsigned long anon_nr)
{
	long isolate_file_nr = 0, isolate_anon_nr = 0;
	unsigned long reclaimed;
	LIST_HEAD(folio_list);

	if (file_nr) {
		isolate_file_nr = isolate_file_folios(file_name, file_nr, &folio_list,
					       NULL);
	}

	if (anon_nr) {
		isolate_anon_nr = isolate_anon_folios(anon_pid, anon_start, anon_end,
					       anon_nr, &folio_list, NULL);
	}

	if (isolate_file_nr <= 0 && isolate_anon_nr <= 0)
		return -EINVAL;

	/*
	 * For anon pages, if swap devices is async devices (e.g. swapfile),
	 * just move to swapcache first, put it back into LRU and wait for
	 * the write to complete before actually releasing it in the next reclaim.
	 * If swap devices is sync devices (e.g. zram), will reclaim directly.
	 */
	reclaimed = reclaim_pages(&folio_list);

	pr_info("%s: isolate_file_nr=%ld, isolate_anon_nr=%ld, reclaimed=%lu\n",
		__func__, isolate_file_nr, isolate_anon_nr, reclaimed);

	return 0;
}

static int test_reclaim_clean_pages_from_list(const char *file_name,
					      unsigned long file_nr,
					      int anon_pid,
					      unsigned long anon_start,
					      unsigned long anon_end,
					      unsigned long anon_nr)
{
	long isolate_file_nr = 0, isolate_anon_nr = 0;
	unsigned int reclaimed = 0;
	struct zone *zone = NULL;
	LIST_HEAD(folio_list);

	if (file_nr) {
		isolate_file_nr = isolate_file_folios(file_name, file_nr, &folio_list,
					       &zone);
		if (isolate_file_nr > 0) {
			mod_node_page_state(zone->zone_pgdat, NR_ISOLATED_FILE,
					    isolate_file_nr);
		}
	}

	if (anon_nr) {
		isolate_anon_nr = isolate_anon_folios(anon_pid, anon_start, anon_end,
					       anon_nr, &folio_list, &zone);
	}

	if (isolate_file_nr <= 0 && isolate_anon_nr <= 0)
		return -EINVAL;

	/*
	 * Just reclaim clean file pages from folio_list, never reclaim anon pages.
	 */
	reclaimed = reclaim_clean_pages_from_list(zone, &folio_list);

	while (!list_empty(&folio_list)) {
		struct folio *folio = lru_to_folio(&folio_list);

		list_del(&folio->lru);
		if (folio_is_file_lru(folio)) {
			mod_node_page_state(folio_pgdat(folio), NR_ISOLATED_FILE,
					    -folio_nr_pages(folio));
		}
		folio_putback_lru(folio);
	}

	pr_info("%s: zone=%s, isolate_file_nr=%ld, isolate_anon_nr=%ld, reclaimed=%u\n",
		__func__, zone ? zone->name : "none", isolate_file_nr, isolate_anon_nr,
		reclaimed);

	return 0;
}

static int __init reclaim_init(void)
{
	unsigned long anon_nr = 0, file_nr = 0;
	unsigned long anon_start = 0, anon_end = 0;
	int anon_pid = 0;
	bool use_node = false;
	char file_name[128] = "";
	int entry;

	entry = test_demo_entry(demo_entry);
	if (entry < 0)
		return entry;

	parse_anon_param(anon, &use_node, &anon_nr, &anon_pid, &anon_start, &anon_end);
	parse_file_param(file, &use_node, &file_nr, file_name, sizeof(file_name));

	switch (entry) {
	case DEMO_SHRINK_ALL_MEMORY:
		return test_shrink_all_memory(anon_nr + file_nr);
	case DEMO_USER_PROACTIVE_RECLAIM:
		return test_user_proactive_reclaim(anon_nr, file_nr, use_node);
	case DEMO_TRY_TO_FREE_MEM_CGROUP_PAGES:
		return test_try_to_free_mem_cgroup_pages(anon_nr, file_nr);
	case DEMO_TRY_TO_FREE_PAGES:
		return test_try_to_free_pages(anon_nr + file_nr);
	case DEMO_FOLIO_ISOLATE_PUTBACK_LRU:
		return test_folio_isolate_putback_lru(file_name, anon_pid,
						      anon_start, anon_end);
	case DEMO_RECLAIM_PAGES:
		return test_reclaim_pages(file_name, file_nr, anon_pid,
					  anon_start, anon_end, anon_nr);
	case DEMO_RECLAIM_CLEAN_PAGES_FROM_LIST:
		return test_reclaim_clean_pages_from_list(file_name, file_nr,
							  anon_pid, anon_start,
							  anon_end, anon_nr);
	default:
		return -EINVAL;
	}
}

static void __exit reclaim_exit(void)
{
}

module_init(reclaim_init);
module_exit(reclaim_exit);

MODULE_AUTHOR("Vernon Yang <vernon2gm@gmail.com>");
MODULE_DESCRIPTION("Memory Reclaim Subsystem Internal API Test Module");
MODULE_LICENSE("GPL");
