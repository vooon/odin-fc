#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# The generator and the bus library on the PC. Needs uv and GCC 16.
set -eu
cd "$(dirname "$0")/.."
export UV_PROJECT_ENVIRONMENT="$PWD/build/venv"
export LC_ALL=C.UTF-8
CXX=${CXX:-g++}
out=build/bus-test
mkdir -p "$out"
busgen="uv run -q --locked --project tools/busgen"
wiring="lib/bus/test/test.yaml --msg msg --msg lib/bus/test/msg --srv lib/bus/test/srv"

# shellcheck disable=SC2086 # meant to be split
$busgen odin-busgen cpp $wiring --one-program -o "$out/gen"
$busgen python -m unittest discover -q -s tools/busgen/tests

flags="-std=c++26 -O2 -g -Wall -Wextra -Werror -I$out/gen -Ilib/bus/include -Ilib/math/include \
	-isystem third_party/eigen"
build() { # name, more flags
	# shellcheck disable=SC2086
	$CXX $flags $2 lib/bus/test/bus_test.cpp -o "$out/$1" > "$out/$1.log" 2>&1 || echo failed >> "$out/$1.log"
}
# The fences are for the hardware; the sanitizer does not know them, and does
# not need them because every word is atomic.
build plain "-D_GLIBCXX_ASSERTIONS" &
build thread "-fsanitize=thread -Wno-tsan" &
build address "-fsanitize=address,undefined -fno-sanitize-recover=all" &
# A node has no end to write what is not its own.
cat > "$out/foreign.cpp" <<'EOF'
#include "odin/node/control.hpp"
void f() { odin::node::control::attitude.publish({}, 0); }
EOF
# shellcheck disable=SC2086
if $CXX $flags -fsyntax-only "$out/foreign.cpp" 2> "$out/foreign.log"; then
	echo "bus.sh: a node could write a topic of another" >&2
	exit 1
fi
grep -q "has no member named .publish" "$out/foreign.log" || { cat "$out/foreign.log"; exit 1; }
wait
for t in plain thread address; do
	[ ! -s "$out/$t.log" ] || { cat "$out/$t.log"; exit 1; }
	timeout 60 "$out/$t"
done
