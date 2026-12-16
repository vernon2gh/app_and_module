#!/bin/bash

SWAPFILE=/root/swapfile
TESTFILE=/root/testfile
CGROUP=/sys/fs/cgroup/test
FILE_MB=64
ANON_MB=64
SWAPPINESS=$(cat /proc/sys/vm/swappiness)

MB_TO_PAGES() {
	echo $(( ($1 << 20) / 4096 ));
}

age_memcg() {
	if [ ! -r /sys/kernel/debug/lru_gen ]; then
		return
	fi

	local cg id seq found=0
	local col1 col2 col3
	cg=$(cut -d: -f3 /proc/self/cgroup)

	while read -r col1 col2 col3; do
		if [ "$col1" = "memcg" ]; then
			if [ "$col3" = "$cg" ]; then
				found=1
				id=$col2
			elif [ $found -eq 1 ]; then
				break
			fi
		elif [ $found -eq 1 ] && [[ "$col1" =~ ^[0-9]+$ ]]; then
			seq=$col1
		fi
	done < /sys/kernel/debug/lru_gen

	if [ -n "$id" ] && [ -n "$seq" ]; then
		echo "+ $id 0 $seq 200 1" > /sys/kernel/debug/lru_gen
	fi
}

populate_memory() {
	sync; echo 1 > /proc/sys/vm/drop_caches
	dmesg -C

	./a.out $ANON_MB &
	APP_PID=$!
	sleep 1

	ANON_RANGE=""
	local r p o d i rest
	while read -r r p o d i rest; do
		if [ "$p" = "rw-p" ] && [ "$i" = "0" ] && [ -z "$rest" ] &&
		   [ $((0x${r#*-} - 0x${r%-*})) -eq $((ANON_MB << 20)) ]; then
			ANON_RANGE="0x${r%-*}-0x${r#*-}"
			break
		fi
	done < /proc/$APP_PID/maps

	age_memcg
	cat $TESTFILE > /dev/null
}

run_general_test() {
	populate_memory
	if [[ ${!#} == anon=* ]]; then
		set -- "$@,$APP_PID,$ANON_RANGE"
	fi

	echo "==== $@ ===="
	cat /proc/meminfo > origin_meminfo
	cat /proc/vmstat  > origin_vmstat
	if [ -d $CGROUP ]; then
		cat $CGROUP/memory.stat > origin_cgstat
	fi

	insmod mod.ko "$@"

	cat /proc/meminfo > access_meminfo
	cat /proc/vmstat  > access_vmstat
	if [ -d $CGROUP ]; then
		cat $CGROUP/memory.stat > access_cgstat
	fi

	rmmod mod
	kill $APP_PID
	wait $APP_PID
	if [ -d $CGROUP ]; then
		echo $$ > /sys/fs/cgroup/cgroup.procs
		rmdir $CGROUP
	fi

	if [ -f origin_cgstat ]; then
		../common/compare_values origin_cgstat access_cgstat | grep -E "NAME|---|^anon |^file |pgscan|pgsteal"
	fi
	../common/compare_values origin_meminfo access_meminfo | grep -E "NAME|---|MemFree|Cached|AnonPages|SwapFree|Inactive|Active"
	../common/compare_values origin_vmstat access_vmstat | grep -E "NAME|---|pgscan|pgsteal|pswpout|nr_isolated|nr_file_pages|nr_anon_pages"
	rm -f origin_* access_*

	dmesg
}

run_swappiness_test() {
	if [[ $* == *file=* ]] && [[ $* == *anon=* ]]; then
		echo 100 > /proc/sys/vm/swappiness
	elif [[ $* == *anon=* ]]; then
		echo 200 > /proc/sys/vm/swappiness
	else
		echo 0 > /proc/sys/vm/swappiness
	fi

	run_general_test "$@"
	echo $SWAPPINESS > /proc/sys/vm/swappiness
}

run_cgroup_test() {
	mkdir -p $CGROUP
	echo $$ > $CGROUP/cgroup.procs
	run_general_test "$@"
}

fallocate -l 256M $SWAPFILE
chmod 0600 $SWAPFILE
mkswap $SWAPFILE >/dev/null
swapon $SWAPFILE
dd if=/dev/urandom of=$TESTFILE bs=1M count=$FILE_MB 2>/dev/null; sync

run_swappiness_test demo_entry=shrink_all_memory file=$(MB_TO_PAGES 16)
run_swappiness_test demo_entry=shrink_all_memory anon=$(MB_TO_PAGES 16)
run_swappiness_test demo_entry=shrink_all_memory file=$(MB_TO_PAGES 56) anon=$(MB_TO_PAGES 56)

run_cgroup_test  demo_entry=user_proactive_reclaim file=memcg,$(MB_TO_PAGES 16)
run_cgroup_test  demo_entry=user_proactive_reclaim anon=memcg,$(MB_TO_PAGES 16)
run_cgroup_test  demo_entry=user_proactive_reclaim file=memcg,$(MB_TO_PAGES 56) anon=memcg,$(MB_TO_PAGES 56)
run_general_test demo_entry=user_proactive_reclaim file=node,$(MB_TO_PAGES 16)
run_general_test demo_entry=user_proactive_reclaim anon=node,$(MB_TO_PAGES 16)
run_general_test demo_entry=user_proactive_reclaim file=node,$(MB_TO_PAGES 56)  anon=node,$(MB_TO_PAGES 56)

run_cgroup_test demo_entry=try_to_free_mem_cgroup_pages file=$(MB_TO_PAGES 16)
run_cgroup_test demo_entry=try_to_free_mem_cgroup_pages anon=$(MB_TO_PAGES 16)
run_cgroup_test demo_entry=try_to_free_mem_cgroup_pages file=$(MB_TO_PAGES 56) anon=$(MB_TO_PAGES 56)

run_swappiness_test demo_entry=try_to_free_pages file=$(MB_TO_PAGES 16)
run_swappiness_test demo_entry=try_to_free_pages anon=$(MB_TO_PAGES 16)
run_swappiness_test demo_entry=try_to_free_pages file=$(MB_TO_PAGES 56) anon=$(MB_TO_PAGES 56)

run_general_test demo_entry=folio_isolate_putback_lru file=1,$TESTFILE
run_general_test demo_entry=folio_isolate_putback_lru anon=1
run_general_test demo_entry=folio_isolate_putback_lru file=1,$TESTFILE anon=1

run_general_test demo_entry=reclaim_pages file=$(MB_TO_PAGES 16),$TESTFILE
run_general_test demo_entry=reclaim_pages anon=$(MB_TO_PAGES 16)
run_general_test demo_entry=reclaim_pages file=$(MB_TO_PAGES 8),$TESTFILE anon=$(MB_TO_PAGES 8)

run_general_test demo_entry=reclaim_clean_pages_from_list file=$(MB_TO_PAGES 16),$TESTFILE
run_general_test demo_entry=reclaim_clean_pages_from_list anon=$(MB_TO_PAGES 16)
run_general_test demo_entry=reclaim_clean_pages_from_list file=$(MB_TO_PAGES 8),$TESTFILE anon=$(MB_TO_PAGES 8)

swapoff $SWAPFILE
rm -f $SWAPFILE $TESTFILE
