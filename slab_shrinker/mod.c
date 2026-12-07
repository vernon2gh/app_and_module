#include <linux/module.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/shrinker.h>

#define OBJ_NR	1024

static struct kmem_cache *cache;
static struct shrinker *shrinker;
static void *objs[OBJ_NR];
static unsigned long nr_objs;
static DEFINE_SPINLOCK(lock);

/*
 * return the number of freeable items in the cache
 */
static unsigned long shrinker_count(struct shrinker *s, struct shrink_control *sc)
{
	return nr_objs ? nr_objs : SHRINK_EMPTY;
}

/*
 * scan the cache and attempt to free items from the cache.
 */
static unsigned long shrinker_scan(struct shrinker *s, struct shrink_control *sc)
{
	unsigned long freed;

	spin_lock(&lock);
	freed = min(sc->nr_to_scan, nr_objs);
	nr_objs -= freed;
	kmem_cache_free_bulk(cache, freed, &objs[nr_objs]);
	spin_unlock(&lock);

	pr_info("%s: nr_to_scan=%lu, freed=%lu, remain=%lu\n",
		__func__, sc->nr_to_scan, freed, nr_objs);

	return freed ? freed : SHRINK_STOP;
}

static int __init slab_shrinker_init(void)
{
	cache = kmem_cache_create("cache", PAGE_SIZE, 0,
				  SLAB_RECLAIM_ACCOUNT | SLAB_NO_MERGE, NULL);

	for (nr_objs = 0; nr_objs < OBJ_NR; nr_objs++)
		objs[nr_objs] = kmem_cache_alloc(cache, GFP_KERNEL);

	shrinker = shrinker_alloc(0, "shrinker");
	shrinker->count_objects = shrinker_count;
	shrinker->scan_objects = shrinker_scan;
	shrinker_register(shrinker);

	return 0;
}

static void __exit slab_shrinker_exit(void)
{
	shrinker_free(shrinker);

	kmem_cache_free_bulk(cache, nr_objs, objs);
	kmem_cache_destroy(cache);
}

module_init(slab_shrinker_init);
module_exit(slab_shrinker_exit);

MODULE_AUTHOR("Vernon Yang <vernon2gm@gmail.com>");
MODULE_DESCRIPTION("SLAB SHRINKER MODULE");
MODULE_LICENSE("GPL");
