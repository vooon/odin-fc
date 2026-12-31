# odin-fc

The flight stack of [Odin](https://odin-fc.dev), a small quadcopter flight
controller on one Linux-capable chip, the Sophgo SG2002. The operating system
is a separate project, [odin-os](https://github.com/vooon/odin-os).

**State:** a skeleton. The firmware of the real-time core starts, keeps a
heartbeat and records its faults; it drives no pin yet. It passes its tests
under QEMU and runs on the Milk-V Duo 256M, started from the image of
`odin-os`, which packages it. Nothing here flies.

| Processor of the SG2002 | Runs | Source |
| --- | --- | --- |
| C906, the small core | Flight control, on FreeRTOS | `firmware/rtcore/` |
| 8051 | DShot on the motor lines | `firmware/dshot-core/`, [specification](firmware/dshot-core/SPEC.md) |
| Cortex-A53, Linux | Controller, telemetry (not started) | |

## Building

Builds run in the container of `odin-os`; podman or docker is all that is
needed.

```sh
git submodule update --init
./build.sh                # the Milk-V Duo 256M
./build.sh protos-r1      # another board, see boards/
./build.sh test           # every board, the FIT, the firmware under QEMU
tests/bus.sh              # the topic bus on the PC; needs uv and GCC 16 with its sanitizers
make -C firmware/dshot-core test    # the 8051's program in its simulator; needs SDCC and Go
```

The result is `build/<board>/firmware.itb`, a FIT image for a firmware slot of
`odin-os`: the small core's program (`c906l`, started by U-Boot's `rtcore
start`), the 8051's (`dshot-core`, loaded by nothing yet), their hashes and
the identity of the build. `tools/mkfit.sh` makes it.

## Layout

| Path | What |
| --- | --- |
| `boards/<board>/` | What differs between boards: timer, name, and **which motor is on which DShot line** (`board.hpp`) |
| `boards/qemu/` | The board of the tests, with the self-test |
| `lib/dshot/` | DShot frames, port patterns and the motor map; no hardware access |
| `lib/bus/` | [The topic bus](lib/bus/README.md): topics and services between tasks, later also between processes and the cores |
| `lib/math/` | Eigen on the vectors of the messages, without copying |
| `msg/` | Messages shared by everything: vectors, quaternions, matrices |
| `tools/busgen/` | Generator: messages, services and the wiring file to C++ |
| `firmware/` | Programs for the two processors |
| `third_party/freertos-kernel/` | FreeRTOS, unchanged, at a release tag |
| `third_party/eigen/` | Eigen, unchanged, at a release tag |
| `tests/` | Tests of the FIT, of the firmware under QEMU and of the bus on a PC |

## Watching the firmware

The firmware describes itself in a block at `0x8ff00000`
(`firmware/rtcore/src/status.hpp`): start-up stage, heartbeat, the last fault
with its cause and address, and the build. The magic number alone proves
nothing, because RAM keeps it over a restart; a firmware that runs is one
whose heartbeat moves.

## Licence

Apache-2.0. FreeRTOS is under the MIT licence, Eigen under the MPL 2.0. See also
[ETHICAL_USE.md](ETHICAL_USE.md).
