#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# What U-Boot's "rtcore start" and the updater rely on in a firmware FIT.
set -eu
itb=$1
rtcore=$2
board=$3
fail() { echo "fit.sh: $*" >&2; exit 1; }
want() { # node property expected [type]
	got=$(fdtget -t "${4:-s}" "$itb" "$1" "$2") || fail "no $1 $2"
	[ "$got" = "$3" ] || fail "$1 $2 is '$got', not '$3'"
}
want /images/c906l type firmware
want /images/c906l arch riscv
want /images/c906l compression none
want /images/c906l load 8fe00000 x
want /images/c906l/hash-1 algo sha256
want /configurations/odin compatible "$board"
want /configurations/odin firmware c906l
want /images/dshot-core load 5200000 x
fdtget "$itb" / odin,version > /dev/null || fail "no version"
tmp=$(mktemp)
trap 'rm -f "$tmp"' EXIT
dumpimage -T flat_dt -p 0 -o "$tmp" "$itb" > /dev/null
cmp "$tmp" "$rtcore" || fail "the image inside differs"
sum=$(fdtget -t bx "$itb" /images/c906l/hash-1 value | awk '{for (i = 1; i <= NF; i++) printf "%02s", $i}' | tr ' ' 0)
[ "$sum" = "$(sha256sum "$rtcore" | cut -d' ' -f1)" ] || fail "wrong hash"
echo "fit: ok"
