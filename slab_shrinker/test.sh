#!/bin/bash

dmesg -C

insmod mod.ko
cat /proc/slabinfo > origin_slabinfo
echo 2 > /proc/sys/vm/drop_caches
cat /proc/slabinfo > access_slabinfo
rmmod mod.ko

../common/compare_values origin_slabinfo access_slabinfo
dmesg

rm -fr origin_* access_*