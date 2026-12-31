# CLAUDE.md

Guidance for Claude Code in this repository. `README.md` says what the parts
are and how to build and test them.

## Rules

- **Flight code knows no hardware.** Estimator, control, mixer, failsafe and
  protocol parsers are libraries under `lib/`: no FreeRTOS, no register, no
  clock of their own. Time and inputs are arguments, outputs are results. The
  same code runs in a simulator on a PC.
- **Structure:** libraries as in ArduPilot, one per subject; topics from
  `.msg` files connect them. The topic bus is our own, after the idea of PX4's
  uORB, not a port: the same exchange rules inside a process, between Linux
  processes, and between the cores (shared memory, mailbox as a doorbell). A
  task reads topics, calls a library, publishes the result; a library does not
  know topics. Keep it as simple as Flix: static topics, few tasks.
- **Trust nothing this run did not write.** Lengths, indices and pointers from
  registers, from the FIT, from the other core or from memory not yet
  initialised are checked against a bound. RAM and the mailbox keep their
  content over a reset. The self-test starts with garbage in memory for this
  reason; keep it so.
- No heap in the firmware. Tasks and queues have static memory.
- C++ is C++26, with no cap, built with GCC 16.2. No exceptions or RTTI in the
  firmware. A mistake in a constant table should fail to compile.
- What differs between boards goes into `boards/<board>/`, not into `#if` in
  the code.
- `PWR_GPIO` belongs to the 8051 alone; port B to the small core; port A to
  Linux. A port has one output register, so two writers damage each other.
- FreeRTOS's assembly does not read `FreeRTOSConfig.h`. An option it needs
  goes on the command line (`firmware/rtcore/CMakeLists.txt`).
- Linear algebra is Eigen, through `odin/eigen.hpp` and never directly. Its
  types cannot be fields of a message; `view(field)` works in the field's own
  memory. Code that uses it is built without `-ffreestanding`, in a target of
  its own (`eigen_code`).
- What connects tasks goes into a wiring file, not into code. A node uses the
  ends in its `odin/node/<node>.hpp` and nothing of another node.
- QEMU models neither caches nor timing. A passing test says nothing about a
  missing cache clean or a late frame.
- Never write to a board's storage without the owner's explicit go-ahead.
- State whether something is measured, tested in simulation, read or assumed.
- Our code is Apache-2.0, with an SPDX header in every file. GPL projects
  (ArduPilot, Betaflight, Bluejay) and Flix, which has no licence, are for
  reading: take ideas, no code.
- No bench notes, internal hostnames or vendor documents in here.

## Next, in the order the owner gave (2026-12-30)

1. Messages between the small core and Linux: `.msg` files and a generator in
   Python. Done: the bus inside one program (`lib/bus/`). To do: between Linux
   processes, then between the cores.
2. A small hardware layer for DShot with two backends: simulated for SITL, and
   the 8051. ArduPilot's structure and Flix are to be looked at for it.
