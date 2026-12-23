#!/bin/bash

ANON_MB=2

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
}

run_general_test() {
	populate_memory
	if [[ ${!#} == anon=* ]]; then
		set -- "${@:1:$#-1}" "anon=$APP_PID,$ANON_RANGE"
	fi

	echo "==== $@ ===="
	insmod mod.ko "$@"
	rmmod mod
	kill $APP_PID
	wait $APP_PID

	dmesg
}

run_general_test demo_entry=migrate_vma anon=
