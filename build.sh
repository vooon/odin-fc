#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Build the firmware in the container of odin-os.
#
#   ./build.sh [board]    build for a board (default: duo256m); the result is
#                         build/<board>/firmware.itb
#   ./build.sh test       build everything and run the tests
#   ./build.sh shell      shell in the container
#   ./build.sh list       list the boards
#
# Environment:
#   ODIN_BUILDER   container image (default: a local "odin-os-builder" if
#                  there is one, else ghcr.io/vooon/odin-os-builder:latest)
#   ODIN_RUNTIME   podman or docker (default: whichever is installed)

set -eu
cd "$(dirname "$0")"

build() { # board; runs in the container
	board=$1
	out=build/$board
	cmake -G Ninja -S firmware/rtcore -B "$out" \
		-DCMAKE_TOOLCHAIN_FILE="$PWD/firmware/rtcore/toolchain.cmake" \
		-DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
		-DBOARD="$board" -DODIN_VERSION="$ODIN_VERSION" \
		-DODIN_COMMIT_TIME="$ODIN_COMMIT_TIME" > "$out.log" || { cat "$out.log"; return 1; }
	cmake --build "$out"
	# The entry point is the first byte of the binary.
	load=$(od -An -t x4 -j 24 -N 4 "$out/rtcore.elf" | tr -d ' ')
	# shellcheck disable=SC2086 # -m or nothing
	tools/mkfit.sh -o "$out/firmware.itb" -b "$(cat "$out/board.txt")" \
		-r "$out/rtcore.bin" -l "0x$load" -d firmware/dshot-core/build/dshot_core.bin \
		-V "$ODIN_VERSION" -c "$ODIN_COMMIT" -B "$ODIN_BRANCH" -t "$ODIN_COMMIT_TIME" $ODIN_MODIFIED
	ls -l "$out/firmware.itb"
}

boards() {
	for f in boards/*/board.cmake; do
		basename "$(dirname "$f")"
	done
}

if [ "${1:-}" = --inside ]; then
	mkdir -p build
	make -s -C firmware/dshot-core
	if [ "$2" = test ]; then
		# All boards at once; each speaks when it has finished.
		for b in $(boards); do
			(
				set -e
				build "$b"
				tests/fit.sh "build/$b/firmware.itb" "build/$b/rtcore.bin" "$(cat "build/$b/board.txt")"
			) > "build/$b.test.log" 2>&1 &
			pids="${pids:-} $!:$b"
		done
		failed=
		for p in $pids; do
			wait "${p%%:*}" || failed="$failed ${p#*:}"
			cat "build/${p#*:}.test.log"
		done
		[ -z "$failed" ] || { echo "build.sh: failed:$failed" >&2; exit 1; }
		tests/qemu.sh build/qemu
	else
		build "$2"
	fi
	exit
fi

what=${1:-duo256m}
case $what in
list) boards; exit ;;
-h | --help | help) sed -n '3,16p' "$0" | sed 's/^# \{0,1\}//'; exit ;;
shell | test) ;;
*) [ -f "boards/$what/board.cmake" ] || { echo "build.sh: no board '$what'; there are:" >&2; boards >&2; exit 1; } ;;
esac
if [ ! -f third_party/freertos-kernel/tasks.c ] || [ ! -d third_party/eigen/Eigen ]; then
	echo "build.sh: FreeRTOS or Eigen is missing; run: git submodule update --init" >&2
	exit 1
fi

if [ -z "${ODIN_RUNTIME:-}" ]; then
	ODIN_RUNTIME=$(command -v podman || command -v docker) || {
		echo "build.sh: neither podman nor docker found" >&2
		exit 1
	}
	ODIN_RUNTIME=$(basename "$ODIN_RUNTIME")
fi
if [ -z "${ODIN_BUILDER:-}" ]; then
	ODIN_BUILDER=ghcr.io/vooon/odin-os-builder:latest
	! "$ODIN_RUNTIME" image inspect odin-os-builder > /dev/null 2>&1 || ODIN_BUILDER=odin-os-builder
fi
if [ "$ODIN_RUNTIME" = podman ]; then
	user="--userns=keep-id --security-opt label=disable"
else
	user="-u $(id -u):$(id -g)"
fi

# The build identity is taken here: git need not work in the container.
version=$(git describe --always --dirty --tags 2> /dev/null || echo unknown)
commit=$(git rev-parse -q --verify HEAD 2> /dev/null || echo unknown)
branch=$(git symbolic-ref -q --short HEAD 2> /dev/null || echo unknown)
time=$(git log -1 --format=%ct 2> /dev/null || echo 0)
modified=
[ -z "$(git status --porcelain 2> /dev/null)" ] || modified=-m

tty=
[ -t 0 ] && [ -t 1 ] && tty=-it
if [ "$what" = shell ]; then
	set -- sh
else
	set -- ./build.sh --inside "$what"
fi
# shellcheck disable=SC2086 # the options are meant to be split
exec "$ODIN_RUNTIME" run --rm $tty $user -e HOME=/tmp \
	-e UV_CACHE_DIR=/work/build/uv-cache -e UV_PROJECT_ENVIRONMENT=/work/build/venv-container -v "$PWD":/work -w /work \
	-e ODIN_VERSION="$version" -e ODIN_COMMIT="$commit" -e ODIN_BRANCH="$branch" \
	-e ODIN_COMMIT_TIME="$time" -e ODIN_MODIFIED="$modified" "$ODIN_BUILDER" "$@"
