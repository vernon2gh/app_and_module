#!/bin/bash

DEMO=$1

echo 16 > /sys/kernel/mm/hugepages/hugepages-2048kB/nr_hugepages

cat /proc/meminfo > origin_meminfo
./a.out $DEMO &
sleep 1
cat /proc/meminfo > access_meminfo

../common/compare_values origin_meminfo access_meminfo -a

rm -fr origin* access*
killall -s INT -w a.out

echo 0 > /sys/kernel/mm/hugepages/hugepages-2048kB/nr_hugepages