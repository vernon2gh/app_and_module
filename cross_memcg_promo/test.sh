#!/bin/bash

CG=/sys/fs/cgroup/cross_memcg
MEMCG_NR=128
pids=()

dd if=/dev/urandom of=hot.bin  bs=1M count=128 2>/dev/null
dd if=/dev/urandom of=cold.bin bs=1M count=128 2>/dev/null
sync; echo 3 > /proc/sys/vm/drop_caches

mkdir -p $CG
echo +memory > $CG/cgroup.subtree_control
for ((i = 0; i < MEMCG_NR; i++)); do
	mkdir -p $CG/c$i
done

for ((i = 0; i < MEMCG_NR; i++)); do
	(echo $BASHPID > $CG/c$i/cgroup.procs; exec ./a.out $i $MEMCG_NR) &
	pids[i]=$!
done
sleep 10

kill -USR1 ${pids[@]}
sleep 1

cat /proc/vmstat > origin_vmstat
time echo 32M > $CG/memory.reclaim
cat /proc/vmstat > access_vmstat

../common/compare_values origin_vmstat access_vmstat

kill ${pids[@]}
wait ${pids[@]}
for ((i = 0; i < MEMCG_NR; i++)); do
	rmdir $CG/c$i
done
rmdir $CG
rm -f hot.bin cold.bin origin_* access_*
