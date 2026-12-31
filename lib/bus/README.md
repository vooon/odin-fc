# The topic bus

Topics and asynchronous services with connections fixed when the program is
compiled. The idea is that of PX4's uORB and of ROS; the code is our own and
small.

**State:** works inside one program, on Linux (threads) and on FreeRTOS
(tasks). Between Linux processes and between the two cores of the SG2002 it is
designed, not built; the generator refuses such connections.

## Files

A message, `Attitude.msg`, in the fixed-size part of ROS's format:

```
uint8 SOURCE_IMU=1
Quaternionf q
Vector3f rate     # rad/s, body frame
uint8 source
```

Basic types, other messages, arrays of fixed length, constants. No strings and
no variable length. The generator sorts the fields by size, so there are no
holes, and the compiler checks the layout.

A service, `SetMode.srv`, is two of these with `---` between them.

The wiring file says who writes, who reads and where they run:

```yaml
version: 1
domains:
  rtcore: {kind: freertos}        # or linux, where every node is a process
nodes:
  imu: {domain: rtcore}
  control: {domain: rtcore}
  logger: {domain: rtcore}
topics:
  attitude: {msg: Attitude, kind: state, from: imu, to: {control: wake, logger: {max_rate: 50}}}
  event: {msg: Event, kind: queue, depth: 4, from: control, to: {logger: poll}}
services:
  set_mode: {srv: SetMode, server: control, clients: [logger], depth: 2, timeout_ms: 20, attempts: 3}
```

A *state* has a newest value and forgets the others. A *queue* keeps the last
`depth` samples. `wake` ends the reader's wait when a sample comes.

```sh
uv run --project tools/busgen odin-busgen check quad.yaml --msg msg --srv srv
uv run --project tools/busgen odin-busgen cpp quad.yaml --msg msg --srv srv --program rtcore -o build/bus
uv run --project tools/busgen odin-busgen mermaid quad.yaml --msg msg --srv srv
```

`--one-program` instead of `--program` puts all nodes into one Linux program,
for a simulation.

## Code

A node includes its own header and finds there its ends of the topics.
Writing a topic of another node does not compile.

```cpp
#include "odin/node/control.hpp"
#include "odin/eigen.hpp"

namespace ports = odin::node::control;

ports::signal.attach();
for (;;) {
    ports::signal.wait(5000);                       // microseconds
    if (auto a = ports::attitude.update())          // a new one, or nothing
        use(odin::view(a->data.rate), a->time_us, a->missed);
    while (auto call = ports::set_mode.next(now))
        ports::set_mode.reply(*call, odin::bus::Status::done, response, now);
}
```

A client calls `call(request, now)`, gets a number, and later finds the answer
or a timeout with `poll(now)`, which it calls regularly.

## Rules

- One writer per topic. It never waits, and no reader can hold it up.
- One task or thread per node. The ends are not for interrupt handlers.
- A reader always finds the last finished sample, also if it interrupted the
  writer or the writer died in the middle of the next one.
- A reader that falls behind on a queue loses the oldest samples and is told
  how many (`missed`).
- A service request is repeated under its number until it is answered or the
  attempts are used up; the server does the work once. `timeout` means that
  the outcome is unknown.
- A server drops requests older than the timeout, so an old order is not
  carried out late.
