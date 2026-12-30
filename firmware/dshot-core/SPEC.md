# dshot-core, the ESC link on the SG2002's 8051: specification

A task description for the program that runs on the 8051 of the SG2002's
always-on domain and drives the ESC lines of the Odin flight controller. It is
written to be handed to someone who has not seen the rest of the project. The
bench record behind every "measured" below is the project's lab notebook, which
is not in this repository; neither are the first bench programs, named here as
`tools/x51-dshot/`.

Statements are marked **measured** (on the Duo 256M, 2026-12-25), **read**
(SG2002 manual, `duo-files/duo-256M/datasheet/sg2002_trm_en.pdf`),
**source** (read in another project's code on 2026-12-25, section 7.2; not
tested by us), **simulated** (`sim`, not the board) or
**assumed**.

## 1. What the program is for

The flight controller's control loop runs on the SG2002's small RISC-V core
(C906, FreeRTOS). DShot timing is too fine for it to bit-bang beside its other
work. The chip also has an 8051 in its always-on domain with direct access to
one GPIO port. The 8051 does the ESC signalling and nothing else:

```mermaid
sequenceDiagram
    participant C as Small core (control loop)
    participant X as 8051
    participant E as ESCs (up to 6)
    C->>X: 16 port patterns of the frame, then start
    X->>X: clear start
    X->>E: DShot frame on all lines at once
    E-->>X: replies (bidirectional DShot), if enabled
    X->>X: decode replies
    X->>C: six reply values, valid mask, counter
```

Rules set by the owner:

- The 8051 runs no control logic. It sends exactly what it is given, once per
  start. No start, no frame: a dead control loop then means the ESCs see no
  signal and stop the motors by themselves. The program must never repeat a
  frame on its own.
- The 8051 clears the start itself, like acknowledging an interrupt.
- The 8051 decodes the replies itself. The small core receives values, not
  samples.
- Six lines: four motors plus two reserved for a hexacopter.
- The ESC bootloader's one-wire serial (BLHeli / AM32, used through the
  "4-way interface") must be supported as a second mode.
- **The default is safe** (owner, 2026-12-25): bootloader mode only when
  disarmed, throttle only when armed, and in an unknown state neither. The
  small core owns the state; the 8051 checks it itself. See section 4.1.
- The program is small and written for memory safety: fixed buffers, every
  index bounded, no state that survives a start in a way that can go wrong.
  A failure must be visible to the other side (see status, section 6).

## 2. The machine

### 2.1 Core

- Synopsys DW8051 (databook in Milk-V's `duo-8051` repository,
  `doc/d8051_db.pdf`): standard instructions with **its own cycle counts, not
  the classic ones**, and here **8 clocks a cycle** (**measured**: 30 kinds of
  instruction timed on GP9, every one fits the databook's table).
- 256 bytes of internal RAM (**measured**: a loop filled `0x20`..`0xff`
  through `@R0` and read it back intact).
- Timers 0/1, serial port and interrupts are presumably present (**read**:
  the manual mentions "51 timer and 51 uart" and routes the domain's
  interrupts to `int0_n`/`int1_n`); none was tried.
- Clock: the domain's bus clock. On the crystal (default) the core is too slow.
  With `rtcsys_clkmux` (`0x0502501c`) = `0x00003010` and `rtcsys_clkbyp`
  (`0x05025030`) bit 0 cleared it runs from the PLL (**measured**, speed-up
  10.5 times). All timing below is for that setting: 300 MHz, one cycle
  26.7 ns. Common instructions (**measured**):

| Instruction | Cycles | Time |
| --- | --- | --- |
| one byte, registers (`NOP`, `INC Rn`, `ANL A,Rn`) | 1 | 26.7 ns |
| two bytes without a jump (`MOV A,#`) | 2 | 53 ns |
| `SJMP`, `JZ`, `DJNZ Rn`, `MOVC`, `INC DPTR` | 3 | 80 ns |
| `CJNE`, `DJNZ direct`, `LCALL`, `RET` | 4 | 107 ns |
| `MOVX`, read or write, GPIO or mailbox | 3.5 | 93 ns |
| bus access, whole word, with the wait: mailbox / SRAM | | 0.36 / 0.23 us |

  A jump costs the same taken or not. The earlier "37.5 ns a machine cycle" was
  an average over one program and is wrong for any other.
- Measured loops on the fast clock:

| Loop | Time |
| --- | --- |
| `MOV A,#`; `MOVX @DPTR,A`; `CLR A`; `MOVX @DPTR,A`; `SJMP` | 347 ns |
| `MOVX A,@DPTR`; `MOV @R0,A`; `INC R0`; `DJNZ R7` | 226.7 ns |
| DShot300 bit of `tools/x51-dshot/dshot.asm` (three port writes, three counted delays) | 3.29 to 3.33 us |

- No jitter was seen on any output: every period within one 42 ns analyser
  sample over 500 frames. There is nothing else running on the core.

### 2.2 Memory map as the 8051 sees it

- **Code:** the domain's 8 KB SRAM at `0x05200000`, 4 KB of it mapped as
  program memory from address 0 (`reg_51_rom_addr_size` = 12). The other
  cores read and write this SRAM freely, byte by byte, also while the 8051
  runs. The 8051 reads it with `MOVC` only.
- **External data (`MOVX`):** a 64 KB window. Its base is
  `reg_51xdata_doffset0` in `rtcsys_mcu51_ctrl1` (`0x05025024`), in 4 KB
  steps. There is one window only (**read**). With the base at `0x05020000`
  (the setting used) the always-on peripherals are in reach and the SRAM is
  not:

| `MOVX` address | Block | Absolute |
| --- | --- | --- |
| `0x0000` | timers | `0x05020000` |
| `0x1000` | GPIO port (`PWR_GPIO`) | `0x05021000` |
| `0x2000` | UART | `0x05022000` |
| `0x4000` | mailbox | `0x05024000` |
| `0x5000` | control block (`RTC_CTRL`) | `0x05025000` |

- **A `MOVX` write replaces the whole 32-bit register** in the GPIO block and
  in the mailbox: the addressed byte gets the value, the other three become
  zero (**measured**). In the SRAM bytes are written singly, but `MOVX`
  cannot reach it with this window.
- `MOVX` reads of single bytes work as expected (**measured** on GPIO input
  register, mailbox, `sw_reg0`/`sw_reg1_por` of the control block).
- **Full-word access to any address: the bus-access registers** (the vendor
  calls them "robot"; from Milk-V's public `duo-8051` repository,
  `sdcc/mars/include/cvi_reg.h`, and **measured**). Special function
  registers: address `0xf8`..`0xfb` (low byte first), write data
  `0xf4`..`0xf7`, read data `0xe4`..`0xe7`, control `0xf3` (bit 0 write,
  bits 2:1 size, 2 = 32 bits), fire `0xf2` (write 1, reads 0 when done).
  Tested: a word written to the SRAM (`0x05200400`), a word written to a
  mailbox slot, a word read from the SRAM and written back elsewhere. This
  works whatever the data window is, so **the 8051 can read and write its
  own SRAM as data this way**. With size 0 one byte is written, taken from
  the write-data register of the same byte lane as the address (a write to
  `...05` stored write-data byte 1). Time per access: not measured.
- **The address registers do not read back:** `bus_a0 += 4` in C never advanced
  (**measured**). Keep the address in a variable and write it.
- The same header names two more registers, not tried: `0xfc`/`0xfd`, the
  data window's offset, writable by the 8051 itself, and a code banking
  register.

### 2.3 The lines

- GPIO block: data `0x1000`, direction `0x1004`, input `0x1050` (DesignWare
  layout). The six lines are `PWR_GPIO[18..23]`: bits 2..7 of byte 2, so
  data byte `0x1002`, direction byte `0x1006`, input byte `0x1052`.
- One `MOVX` to `0x1002` sets all six lines in the same instant and zeroes
  every other output of the port. Nothing else may be an output on this port.
- **Linux must not write this port either (measured):** its heartbeat LED
  (`blue:status`, `PWR_GPIO[2]`) writes the same data register and pulled the
  idle-high GP9 low until the next frame, 0.4 to 2.2 ms here, 3 to 4 times in
  300 frames; none in 600 frames with the LED's trigger set to `none`. A write
  during a frame would damage it. The LED has to go from the device tree
  before an ESC is connected.
- **Lines 5 and 6 as servo outputs instead of motors (owner's idea,
  2026-12-25; not tested):** for auxiliary actuators on a quadcopter. The pins
  of bits 22 and 23 (`SD1_CMD`, `SD1_CLK`) switch to `PWM_8` and `PWM_9` in the
  pin mux (function 7, vendor pin list), so the hardware makes the pulses, the
  small core sets the width, and the 8051 has no part in it: its lines are
  configured to `0x3c` (4.2). The other four pins have `PWM_4..7`. The same switch gave a clean signal for
  `PWM_7` on GP8 (**measured**). A dead small core leaves the last pulse
  repeating; no failsafe is needed for auxiliary actuators (owner).
- Header pins on the Duo 256M: bit 18 GP9, 19 GP4, 20 GP5, 21 GP8, 22 GP7,
  23 GP6. On today's prototype these carry the console (GP4, GP5) and the
  IMU's SPI (GP6..GP9), so only GP9 (output) and GP8 (input) are used for
  tests; the board will be rewired when this works.
- The input register shows a pin whatever its pin function (**measured**).
- Pull-ups on the lines when they are inputs: not examined.

### 2.4 Mailbox as the exchange area

- Slots at `0x4400`..`0x441c` (absolute `0x05024400`): 8 words that are
  plain storage, readable and writable by all cores (**measured**; the words
  from `0x4420` up read zero whatever is written). With `MOVX` each word
  carries one byte, at its lowest address; with the bus-access registers a
  whole word.
- The domain's SRAM above the program is the roomier exchange area: both
  sides read and write it (2.2).
- They hold random values after power-on (**measured**): whoever starts the
  8051 clears them first.
- The manual lists `mbox0_int` and the timers among the sources of the
  8051's interrupt 1 (`rtcsys_mcu51_ictrl1`, `0x0502507c`, a mask). Not
  tried. A polled start is acceptable; an interrupt is welcome.
- `sw_reg0` (`0x5060`) and `sw_reg1_por` (`0x5064`) are two more byte
  registers both sides can use (**measured**).

### 2.5 Starting, stopping, watching (from Linux, for the bench)

```sh
devmem 0x05025018 32 0x001FFFFD     # 8051 into reset
# write the program to 0x05200000.. as 32-bit words, clear 0x05024400..0x0502443c
devmem 0x0502501c 32 0x00003010     # fast clock
devmem 0x05025030 32 0xFFFFFFFE
devmem 0x05025024 32 0x05020000     # data window on the peripherals
devmem 0x05025018 32 0x001FFFFF     # run
devmem 0x0502505c 32 0x10; devmem 0x05025090 32   # low 16 bits: program counter
```

Restore after a test: reset bit back, `0x05025030` = `0xFFFFFFFF`,
`0x0502501c` = `0x00001000`, `0x05025024` = `0x05200000`, GPIO data 0 and
direction `0x4` (the board's LED is `PWR_GPIO[2]`).

The program counter snapshot is the only debugger. There is no trap and no
core dump.

## 3. Signals

### 3.1 DShot frame (out)

- 16 bits, most significant first: 11 bits throttle, 1 bit telemetry
  request, 4 bits checksum. The small core computes the frame; the 8051 does
  not look inside.
- Bit period: 3.333 us at DShot300, 1.667 us at DShot600. A 1 is high for
  three quarters of the bit (2.5 us / 1.25 us), a 0 for three eighths
  (1.25 us / 0.625 us).
- Bidirectional DShot inverts the line: idle high, the pulses are low. The
  frame's checksum is inverted too, but that is the small core's business.
- DShot300 is the working rate. DShot600 frames were sent correctly by the
  test program but leave almost no spare cycles in the bit loop: support it
  only if it costs nothing.

### 3.2 Reply (in), bidirectional DShot

- After the frame the controller releases the line; the ESC answers about
  30 us after the frame's end (**source**: Bluejay sets its delay for "~30 us
  after receiving", Betaflight and PX4 plan for 30 us). **Measured** on the Flywoo GOKU G45M,
  channel 1: 25.5 to 25.7 us after the frame's last edge, motor stopped.
- Reply bit rate is 5/4 of the frame's: 2.667 us a bit at DShot300 (**measured
  2.55 us on that ESC, 4.4 % short**; the decoder is tested to 6 % either way), 1.333 us
  at DShot600. Each ESC answers on its own line at its own moment and with
  its own clock tolerance (a few per cent).
- 21 line levels. The first is always low (the line idles high). A change of
  level between neighbours is a 1, no change a 0: that gives 20 bits.
- The 20 bits are four 5-bit codes, most significant first. Code to nibble:

| Code | Nibble | Code | Nibble | Code | Nibble | Code | Nibble |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `0x19` | 0 | `0x1d` | 4 | `0x1a` | 8 | `0x1e` | c |
| `0x1b` | 1 | `0x15` | 5 | `0x09` | 9 | `0x0d` | d |
| `0x12` | 2 | `0x16` | 6 | `0x0a` | a | `0x0e` | e |
| `0x13` | 3 | `0x17` | 7 | `0x0b` | b | `0x0f` | f |

  Any other code is an error.
- The four nibbles are a 12-bit value and a 4-bit check; the XOR of the four
  nibbles must be `0xf`. The value is the electrical period (3 bits exponent,
  9 bits mantissa) or an extended-telemetry item; the 8051 passes the 16 bits
  on unchanged.

### 3.3 Bootloader serial (second mode)

- BLHeli_S, Bluejay and AM32 bootloaders talk half-duplex serial on the
  signal line, 19200 baud, 8N1, idle high, least significant bit first, bit
  time 52 us (**source**: AM32's bootloader and Betaflight's 4-way code agree).
- AM32's bootloader drops a command when the gap between two bytes exceeds
  5 bit times (260 us), and starts the firmware when the line is low for more
  than 20 ms (**source**). So the 8051 needs a whole block buffered before it
  starts sending; Betaflight's data blocks are up to 256 bytes plus 2 of
  checksum, more than the internal RAM: they must come from the SRAM.
- The 8051's part is the wire only: select one line, send bytes, receive
  bytes. The 4-way interface protocol that a configurator speaks is handled
  on the Linux side.

## 4. Interface to the small core

Implemented in `dshot_core.c` (C, with the timed loops in `timed.asm`).
Run on the board on GP9 only (section 7). The mailbox's eight 32-bit words are
enough for everything but bulk data, because the 8051 writes whole words
through the bus-access registers (2.2). The small core must write whole words
too. Bytes 0 to 3 of a word, little endian:

| Word | Address | Written by | Bytes |
| --- | --- | --- | --- |
| 0 | `0x05024400` | small core; cleared by the 8051 | mode, lines, flags (bit 0 inverted, bit 1 raw capture to the SRAM at `+0x1000`), wait |
| 1 | `0x05024404` | small core | state (`0xa5` armed, `0x5a` disarmed, anything else unknown), lines to drive, the same inverted, 0 |
| 2 | `0x05024408` | 8051, last | count, valid lines, errors, last mode |
| 3 to 5 | `0x0502440c` | 8051 | six replies, 16 bits each, `0xffff` = none |
| 6 | `0x05024418` | 8051 | bad lines, program version, bytes received (16 bits) |
| 7 | `0x0502441c` | small core | bytes to send, bytes to receive (16 bits each) |

In the SRAM: `+0xc00` the 16 port patterns of a frame, `+0xd00` bytes to send,
`+0xe80` bytes received (384 at most each). Line `k` is bit `2+k` everywhere.

- Modes: 1 frame, 2 bootloader serial, 3 set the lines to fixed levels (for
  leaving a bootloader). In mode 1 `lines` says **whose replies to read after
  this frame**, 0 for none: one, two or all, as the small core likes.
- Errors, never cleared by the 8051: `0x01` not allowed in this state (refused, or a stop frame sent instead), `0x02` bad
  mode or argument, `0x04` more edges than the buffer holds, `0x08` a bus access
  did not finish, `0x10` serial framing, `0x20` lines not configured, not valid, or
  changed while armed.
- Order: patterns, then the command word; then wait for the count to change.
  At its start the program clears the command and writes its version, so wait
  for that first.
- In mode 2 `wait` is the patience for the first byte in units of about 3 ms;
  the line stays released afterwards. GP9 then stayed high for the 0.8 s
  watched (**measured**; the IMU's select input hangs on it, so whose pull-up
  that is, is not known). The other five lines are to be checked.

### 4.1 State: armed, disarmed, unknown

Rule (owner, 2026-12-25): the default is safe, so an unknown state allows
neither turning motors nor the bootloader. Implemented:

| State byte | Frames | Bootloader serial, fixed levels |
| --- | --- | --- |
| `0xa5` armed | as given | refused |
| `0x5a` disarmed | values 0 to 47 (stop and commands) as given; with a throttle on any line, a stop frame on all | allowed |
| anything else, as after power-on | stop frame, whatever was given | refused |

- The 8051 reads the state at every command, and while it waits for a serial
  answer. Whatever it did not allow sets the error bit `0x01`.
- **A stop frame instead of silence:** without a frame the ESC keeps the last
  throttle for up to half a second and then falls into its bootloader (7.3). This is the
  one exception to "sends exactly what it is given"; still one frame a start.
- The small core must refuse to arm while a serial command runs (the count has
  not changed yet). The check on the Linux side is a courtesy, not the protection.
- Simulated with all 256 state bytes and values around 48; on the board the refusal of
  serial in the unknown state was seen.

### 4.2 One binary, configured at run time

Owner, 2026-12-25: the program is configurable and is simply placed in the firmware FIT, beside
the small core's image. So there are no build variants:

- **Lines to drive** come in word 1: bits 2 to 7, and the same byte inverted as a
  check against what a power-on leaves there. All six (`0xfc`) for a
  hexacopter, `0x3c` for a quadcopter with servo outputs, `0x04` for the bench.
- Until a valid set has come the program does not touch the port and reports
  `0x20`. An invalid set later leaves the old one in force.
- While armed the set does not change; to change it: disarmed state with the
  new lines, one command, then arm. The first set after a start is taken in any
  state, so that a restarted 8051 works again in flight.
- Normal or inverted DShot, whose replies to read, and the raw capture are
  chosen per command. The frame rate is the small core's.
- **Which motor is on which line is not the 8051's business** (owner,
  2026-12-30: configurable, at least when compiling; boards differ). The
  small core has the map, one per board in `boards/<board>/board.hpp`: it
  orders the bits of the patterns by it, and the replies, which come in line
  order, back to motors (`lib/dshot`). `protos-r1` has motors 1 to 4 on lines
  0, 3, 4 and 5, so its set is `0xe4`.
- The small core takes the set from that map. The program is in the firmware
  FIT as the image `dshot-core`. Not done yet: loading and starting it.
- Simulated: all 63 sets, and invalid bytes. Not yet run on the board (the board
  tests below were made with version 1, built for GP9 only).

What others do (**source**): ArduPilot drops the whole MSP/4-way input while
armed (`AP_BLHeli::protocol_handler`). In Betaflight the path from
`MSP_SET_PASSTHROUGH` to `esc4wayInit()` has no armed check that we could find,
and `esc4wayInit()` disables the motors at once.

## 5. Requirements

1. On a start: clear it, send the frame on all six lines with the timing of
   3.1, edges of all lines in the same instant.
2. With replies enabled: release the lines, capture, decode every line,
   publish the six values and the valid mask, then bump the counter. The
   counter changes last.
3. Never send without a start. Never block for ever: every wait is bounded.
4. A line without an ESC, a garbled reply or a late one costs that line's
   value only.
5. **Speed.** The control loop wants 1 kHz at least and more if it is free.
   Frame, turnaround and reply take about 0.14 ms at DShot300; the decoding
   of six lines should fit in 0.1 ms, and less is better. See section 7.
6. Size: the program and its tables fit the 4 KB of code memory with room
   to spare; internal RAM is 256 bytes for everything.
7. **C through SDCC wherever possible, small** (owner, 2026-12-25); assembly for
   the timed loops only. SDCC's tools have the prefix `sdcc-` on Fedora.
8. Every delay constant carries a comment saying what was measured with it.
9. What each state allows is enforced by the 8051 (section 4.1).

## 6. Failure reporting

A hung 8051 looks exactly like a slow one. At the least: the counter of 4,
and one byte of flags that are set and never cleared by the 8051 (start
while busy, capture overrun, an impossible state reached). The other side
can also read the program counter (2.5).

## 7. The decoder

**State:** the C program stores edges instead of samples and reads any chosen
lines after a frame. **Simulated**, from command to published result, DShot300,
replies starting 27 to 33 us after the frame, bit length within 3 %, edges
jittering by 0.1 us, 1500 frames a row (within 6 % since the real ESC was
measured; the numbers stay the same within 2 us, and with six lines 9 replies of 9000 are lost):

| Lines read | Mean | Worst | Replies decoded |
| --- | --- | --- | --- |
| 1 | 249 us | 257 us | all |
| 2 | 317 us | 337 us | all |
| 4 | 510 us | 563 us | all |
| 6 | 745 us | 813 us | 8995 of 9000 |

**Measured on the board** (version 1, then a build for GP9 only): 300 of 300
frames normal and 300 of 300 inverted decode, bit 3.29 to 3.33 us; all eight
bootloader-mode and level commands given while armed were refused without an edge on the
line; 8 serial bytes read back right, 519.3 us a byte (nominal 520.8, simulator 519.2).

So a quadcopter can read all four at a 1 kHz loop, and one or two a frame above
about 2 kHz. No wrong value was passed as good. The program is 1760 bytes; the check of the state
adds about 10 us to these times.
Known limits: the edge buffer holds 72 edges (a valid reply has at most 18, so
four lines always fit; six normally do); a line full of noise can fill it
and cost the other lines of that frame their values (`0x04`). **A real ESC answers (measured
2026-12-25):** GP9 on M1 of the G45M, zero throttle: every frame answered, no
bad reply; motor turning on a sine of throttle 100 to 400 for 9 s: 797 of 797
replies looked at were valid, 24 000 to 101 000 electrical turns a minute. **The ESC's bootloader answers
too:** identify, set address and read, up to 51 bytes in one go, checksums right.
Not measured: more than one line.

The rest of this section is the way there: the assembly baseline and the survey.

The capture cannot be avoided: one pass of the tightest sampling loop is
227 ns and holds no time to decode anything. What is open is how to capture
and decode so that six lines cost little.

- **Baseline (`esc.asm`):** 128 samples of the port at four per reply bit
  (never calibrated), then for each line a walk
  over the samples that measures runs of equal level, turns a run of `n`
  samples into `(n+2)/4` bits and feeds the code bits into the table lookup.
  **Measured: 380 us for six lines including the publishing** (GP9 pulse,
  193 runs, 379.8 to 379.9 us). Results correct on the generated
  capture as far as the mailbox could hold them. That is four times the
  target: the walk costs 9 cycles a sample and is done six times.
- SDCC's simulator (`s51 -t 8052`, on Fedora `sdcc-s51`) runs the program
  with breakpoints and cycle counts; it found the baseline's one bug faster
  than the board would have.
- Directions not tried: fewer samples a bit (three), storing only the
  changes of the port with a time count (a line then has at most 21 events),
  work done inside the capture loop's spare cycles, a table-driven walk over
  all six lines at once, the timers' capture or the UART for anything.
- Constraints on any scheme: the lines are not synchronous to each other,
  bit lengths differ by a few per cent between ESCs, and the first edge of
  each reply comes when the ESC likes.

### 7.1 Not every line in every frame

PX4 and ArduPilot do not read every motor after every frame: they capture one
channel per timer and go round (**source**). The `lines` byte of the command
allows the same. Which rate per motor the RPM filter needs is open.

### 7.2 What other implementations do

| Project | Reply capture | Decoding | Use to us |
| --- | --- | --- | --- |
| Betaflight, bit-bang | Port sampled by timer and DMA, 3 samples a bit, 140 samples | One line at a time: find edge, bits = `(n+1)/3`, table | Same method as our baseline; shows that 3 samples a bit serve in practice |
| Betaflight, RP2350 | PIO, 128 samples from the first edge, 5.6 a bit | Run lengths through three thresholds, not a division; calibrates them on the known zero-RPM reply | Thresholds; calibration. Its comments expect 5 to 8 % bad replies with motors turning |
| ArduPilot | Timer capture by DMA, one channel per group and frame | Differences of edge times, rounded; table | Going round the lines; edge times |
| PX4 | Timer capture by DMA, one channel per timer and frame | As above; bit length tracked per ESC from the shortest interval | Going round; per-ESC bit length |
| Bluejay (8051 in the ESC) | Not applicable: it sends the reply | Sixteen unrolled code routines writing pulse times, sent by a timer interrupt | See below |

- All of them take the last run's length from what is missing to 21 bits,
  since it merges with the idle level. The baseline does so too.
- A valid reply has runs of 1, 2 or 3 bits only; a longer one can be rejected
  at once.
- **Bluejay is not software alone.** Its DShot input uses Timer 0 gated by the
  input pin and an interrupt per bit that stores the timer's value; the frame
  is decoded afterwards in unrolled code. Its core runs at 24 or 48 MHz with
  far fewer clocks per instruction than ours, and it serves one line. DShot600
  is disabled on the 24 MHz BB1 parts. What carries over: unrolled code
  instead of loops, `jmp @a+dptr` tables, register banks instead of saving
  registers. Its gating does not: our manual routes only shared,
  level-triggered interrupts to the 8051 (one `gpio_int` for the whole port).
- No published decoder without timer capture, DMA or PIO was found (one web
  search, not exhaustive).
- Licences: Bluejay, Betaflight and ArduPilot are GPL version 3. Copying code
  from them would move ours (GPL-2.0-or-later) to version 3; ideas do not.

### 7.3 Signal loss with an idle-high line

Bidirectional DShot idles high, and a high line is also how an ESC is told to
stay in its bootloader (**source**):

- AM32 armed and without frames for about 0.5 s switches off and resets. Its
  bootloader then finds the line high and **stays there** until the line goes
  low for more than 20 ms. Bluejay gives up after ten periods of 16 ms and
  goes to its bootloader if the line is high for about 150 ms at start.
- Until that timeout the motors run on at the last throttle. "No start, no
  frame" therefore stops them after up to half a second, not at once.
- **Measured** on the G45M: without frames, line high, it sat in its bootloader;
  after 100 ms of low (mode 3) and new frames it answered DShot again within about 2 s.
- After a restart of the control loop the ESCs may sit in the bootloader and
  ignore DShot. The way out is the line low for more than 20 ms, which the
  8051 allows only when disarmed; the small core has to do it before arming.

## 8. Testing

- Logic analyser (fx2lafw, 24 MHz, `sigrok-cli`) on GP9 and GP8.
- Output timing: GP9, as in the bench log.
- A known input signal without an ESC: GP8 can be switched to the SoC's
  `PWM[7]` (pin function 7 in `0x030010dc`; controller at `0x03061000`,
  100 MHz count, low time `0x018`, period `0x01c`, output enable `0x0d0`
  bit 3, start `0x044` bit 3). A square wave only; a full reply needs a
  generated capture (mode 3) or the real ESC.
- Simulator: `make -C firmware/dshot-core test` builds the program and runs it against
  modelled lines, ESCs and a bootloader, with noise, a stuck bus and every value of
  the armed flag. Instructions checked against SDCC's
  `s51` on one program; times are the DW8051's as measured, which `s51` does not know.
- Decoder of the baseline: the self-test mode with a generated capture of six lines (four
  good replies with different start offsets and bit lengths 0.97 to 1.03 of
  nominal, one silent line, one with a wrong check), results compared with
  the expected values, time taken from the GP9 pulse.
- Real ESC: Flywoo GOKU G45M (AM32, bidirectional DShot300 verified earlier
  from the small core), after rewiring one motor line to one of the six.
  No propellers.
- Nothing here writes to the board's storage: the program lives in the
  domain's SRAM and is gone after a power cycle.

## 9. Files

| Path | What |
| --- | --- |
| `tools/x51-dshot/dshot.asm`, `build.py` | First generator: a fixed frame on GP9, DShot300 and 600, measured |
| `tools/x51-dshot/sample.asm` | Sampling-rate test |
| `tools/x51-dshot/esc.asm` | First bench version of the whole program with the baseline decoder, superseded |
| `dshot_core.c`, `timed.asm`, `sim/` | The program, its timed loops, the simulator with the tests |
