#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Pack the firmware into a FIT image, the file that goes into a firmware slot.
#
#   mkfit.sh -o firmware.itb -b <board compatible> -r rtcore.bin -l <load address>
#            [-d dshot_core.bin] [-V version] [-c commit] [-B branch] [-t time] [-m]
#
# U-Boot's "rtcore start" needs the image "c906l": type firmware, architecture
# riscv, a hash, and a load address equal to the core's start address. The
# 8051's program is the image "dshot-core"; U-Boot has no name for that
# architecture, so none is given, and nothing loads that image yet.
#
# -t is the time of the commit (seconds since 1970), so that a build can be
# repeated bit for bit. -m marks a build from a modified tree.

set -eu

out= board= rtcore= load= dshot= version=unknown commit=unknown branch=unknown time=0 modified=
while getopts o:b:r:l:d:V:c:B:t:m opt; do
	case $opt in
	o) out=$OPTARG ;; b) board=$OPTARG ;; r) rtcore=$OPTARG ;; l) load=$OPTARG ;;
	d) dshot=$OPTARG ;; V) version=$OPTARG ;; c) commit=$OPTARG ;; B) branch=$OPTARG ;;
	t) time=$OPTARG ;; m) modified=1 ;;
	*) exit 2 ;;
	esac
done
if [ -z "$out" ] || [ -z "$board" ] || [ -z "$rtcore" ] || [ -z "$load" ]; then
	echo "mkfit.sh: -o, -b, -r and -l are needed" >&2
	exit 2
fi
for text in "$board" "$load" "$version" "$commit" "$branch" "$time"; do
	case $text in
	*[!A-Za-z0-9._,/+-]*) echo "mkfit.sh: not usable in a FIT: $text" >&2; exit 2 ;;
	esac
done

# The 8051 runs from 4 KB of the SRAM; its program must end below the area
# used for the exchange (firmware/dshot-core/SPEC.md).
check_size() {
	size=$(wc -c < "$1")
	if [ "$size" -eq 0 ] || [ "$size" -gt "$2" ]; then
		echo "mkfit.sh: $1 has $size bytes, allowed are 1 to $2" >&2
		exit 1
	fi
}
check_size "$rtcore" 1048576
[ -z "$dshot" ] || check_size "$dshot" 3072

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp "$rtcore" "$tmp/rtcore.bin"
[ -z "$dshot" ] || cp "$dshot" "$tmp/dshot_core.bin"

{
	cat <<EOF
/dts-v1/;
/ {
	description = "Odin firmware $version";
	#address-cells = <1>;
	odin,version = "$version";
	odin,commit = "$commit";
	odin,branch = "$branch";
	odin,date = "$(date -u -d "@$time" +%Y-%m-%dT%H:%M:%SZ)";
${modified:+	odin,modified;
}	images {
		c906l {
			description = "Real-time core";
			data = /incbin/("rtcore.bin");
			type = "firmware";
			arch = "riscv";
			compression = "none";
			load = <$load>;
			entry = <$load>;
			hash-1 { algo = "sha256"; };
		};
EOF
	[ -z "$dshot" ] || cat <<EOF
		dshot-core {
			description = "DShot on the 8051";
			data = /incbin/("dshot_core.bin");
			type = "firmware";
			compression = "none";
			load = <0x05200000>;
			hash-1 { algo = "sha256"; };
		};
EOF
	cat <<EOF
	};
	configurations {
		default = "odin";
		odin {
			compatible = "$board";
			firmware = "c906l";
EOF
	[ -z "$dshot" ] || echo '			loadables = "dshot-core";'
	printf '\t\t};\n\t};\n};\n'
} > "$tmp/firmware.its"

(cd "$tmp" && SOURCE_DATE_EPOCH=$time mkimage -f firmware.its firmware.itb > mkimage.log 2>&1) || {
	cat "$tmp/mkimage.log" >&2
	exit 1
}
cp "$tmp/firmware.itb" "$out"
