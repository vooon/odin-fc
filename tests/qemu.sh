#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Start the firmware as the board does: the plain binary at its address, with
# garbage in the rest of its memory and in the shared block.
#
#   qemu.sh <build directory of the qemu board>
set -eu
dir=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

size=$(wc -c < "$dir/rtcore.bin")
start=$((0x8fe00000 + (size + 4095) / 4096 * 4096))
# Not zero anywhere, and the same in every run.
awk 'BEGIN { for (i = 0; i < 131072; i++) printf "%c%c%c%c%c%c%c%c", 165, 195, 240, 15, 90, 60, 1 + i % 255, 222 }' \
	< /dev/null > "$tmp/garbage"
head -c $((0x8ff00000 - start)) "$tmp/garbage" > "$tmp/ram"
head -c 4096 "$tmp/garbage" > "$tmp/shared"

run() { # number of the test
	# QEMU starts at 0x80000000: two instructions there jump to the firmware.
	timeout 60 qemu-system-riscv64 -M virt -cpu thead-c906 -m 256M -bios none \
		-display none -monitor none -serial stdio \
		-device loader,addr=0x80000000,data=0x000280670fe00297,data-len=8 \
		-device loader,file="$dir/rtcore.bin",addr=0x8fe00000,force-raw=on \
		-device loader,file="$tmp/ram",addr="$start",force-raw=on \
		-device loader,file="$tmp/shared",addr=0x8ff00000,force-raw=on \
		-device loader,addr=0x8ff01000,data="$1",data-len=4 < /dev/null 2>&1
}
expect() { # number, description, text
	code=0
	out=$(run "$1") || code=$?
	printf '%s: %s\n' "$2" "$out" | tr '\n' ' '
	echo
	case $out in
	*"$3"*) ;;
	*) echo "qemu.sh: $2: expected '$3', exit code $code"; return 1 ;;
	esac
}
pids=
start() { # number, description, text
	expect "$@" > "$tmp/$1.out" &
	pids="$pids $!"
}
start 0 "start, tick, FPU, bus" PASS
start 1 "illegal instruction" "FAULT kind 0x0000000000000001 mcause 0x0000000000000002"
start 2 "index out of bounds" "FAULT kind 0x0000000000000003"
start 3 "stack overflow" "FAULT kind 0x0000000000000004"
failed=
for p in $pids; do
	wait "$p" || failed=1
done
cat "$tmp"/*.out
[ -z "$failed" ] || exit 1
echo "qemu: ok"
