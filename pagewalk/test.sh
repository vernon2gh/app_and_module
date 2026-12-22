#!/bin/bash

TESTFILE=/root/testfile
FILE_MB=4
ANON_MB=4

populate_memory() {
	sync; echo 1 > /proc/sys/vm/drop_caches
	dmesg -C

	./a.out $ANON_MB $TESTFILE &
	APP_PID=$!
	sleep 1

	ANON_RANGE=""
	FILE_RANGE=""
	local r p o d i rest
	while read -r r p o d i rest; do
		if [ "$p" = "rw-p" ] && [ "$i" = "0" ] && [ -z "$rest" ] &&
		   [ $((0x${r#*-} - 0x${r%-*})) -eq $((ANON_MB << 20)) ]; then
			ANON_RANGE="0x${r%-*}-0x${r#*-}"
		elif [ "$rest" = "$TESTFILE" ]; then
			FILE_RANGE="0x${r%-*}-0x${r#*-}"
		fi
	done < /proc/$APP_PID/maps
}

run_general_test() {
	populate_memory
	if [[ ${!#} == anon=* ]]; then
		set -- "${@:1:$#-1}" "anon=$APP_PID,$ANON_RANGE"
	elif [[ ${!#} == file=* ]] && [[ $* == *walk_page_range* ]]; then
		set -- "$@,$APP_PID,$FILE_RANGE"
	fi

	echo "==== $@ ===="
	insmod mod.ko "$@"
	rmmod mod
	kill $APP_PID
	wait $APP_PID

	dmesg
}

dd if=/dev/urandom of=$TESTFILE bs=1M count=$FILE_MB 2>/dev/null; sync

run_general_test demo_entry=walk_page_range file=$TESTFILE
run_general_test demo_entry=walk_page_range anon=
run_general_test demo_entry=rmap_walk file=$TESTFILE
run_general_test demo_entry=rmap_walk anon=

rm -f $TESTFILE
