// SPDX-License-Identifier: GPL-2.0-or-later
//
// dshot-core on the SG2002's 8051: DShot out, replies in, bootloader serial.
// Specification: SPEC.md.
//
// It acts only on a command and once per command. Everything is C except the
// loops whose cycles count, in timed.asm.
//
// Exchange area, little endian. The mailbox holds eight 32-bit words; a word
// is always written whole, through the bus-access registers.
//
//   word            by          bytes 0..3
//   0  0x05024400   small core  mode, lines, flags, first-byte timeout (units of 3 ms)
//                               cleared by the 8051 when it takes the command
//   1  0x05024404   small core  state: ARMED, DISARMED, anything else is unknown;
//                               lines to drive; the same inverted; 0
//   2  0x05024408   8051        count, valid lines, errors (sticky), last mode
//   3..5            8051        six replies, 16 bits each, 0xffff = none
//   6  0x05024418   8051        bad lines, version, received bytes (16 bits)
//   7  0x0502441c   small core  bytes to send, bytes to receive (16 bits each)
//
// Word 2 is written last. Line k is bit 2+k everywhere.
// SRAM (0x05200000): +0xc00 16 port patterns of the frame, +0xd00 bytes to
// send, +0xe80 bytes received, +0x1000 the raw capture if asked for. The
// program ends below +0xc00.
//
// One binary for every airframe: which lines are ours is configuration. None
// are until the first valid word 1, and while armed the set does not change.

#include <stdint.h>

#define VERSION 2

// What the small core says allows this and nothing more:
//   ARMED      any frame, no bootloader serial or levels
//   DISARMED   frames without throttle (values 0 to 47), serial, levels
//   unknown    motor stop frames only; so it is after power-on
#define ARMED    0xa5
#define DISARMED 0x5a

#define TX_MAX  0x180
#define RX_MAX  0x180

enum { IDLE, FRAME, SERIAL, LEVEL };                    // mode
enum { F_INVERTED = 1, F_DUMP = 2 };                    // flags
enum {                                                  // errors
	E_STATE    = 0x01,      // not allowed in this state: refused, or stop sent
	E_MODE     = 0x02,      // unknown mode or bad argument
	E_OVERFLOW = 0x04,      // more edges than the buffer holds
	E_BUS      = 0x08,      // a bus access did not finish
	E_FRAMING  = 0x10,      // serial: bad start or stop bit
	E_CONFIG   = 0x20,      // lines not valid, or changed while armed; the old ones stay
};

// Data window at 0x05020000. A byte written here clears the rest of its word.
static volatile __xdata __at(0x1002) uint8_t gpio_out;
static volatile __xdata __at(0x1006) uint8_t gpio_dir;
static volatile __xdata __at(0x1052) uint8_t gpio_in;
static volatile __xdata __at(0x4400) uint8_t cmd[4];
static volatile __xdata __at(0x4404) uint8_t arm_state;
static volatile __xdata __at(0x4405) uint8_t lines_wanted;
static volatile __xdata __at(0x4406) uint8_t lines_check;
static volatile __xdata __at(0x441c) uint8_t lengths[4];

static const __code __at(0x0c00) uint8_t patterns[16];
static const __code __at(0x0d00) uint8_t tx[TX_MAX];

// Bus-access registers: any address, whole words. Address and data to write
// are taken as write-only: += on the address did not work on the board.
__sfr __at(0xf2) bus_fire;
__sfr __at(0xf3) bus_ctl;
__sfr __at(0xf4) bus_w0;
__sfr __at(0xf5) bus_w1;
__sfr __at(0xf6) bus_w2;
__sfr __at(0xf7) bus_w3;
__sfr __at(0xf8) bus_a0;
__sfr __at(0xf9) bus_a1;
__sfr __at(0xfa) bus_a2;
__sfr __at(0xfb) bus_a3;

#define EVENTS 72               // four lines of 18 edges

__idata uint8_t event[2 * EVENTS];              // port level, time left
__idata uint8_t pattern[16];
static __idata uint16_t reply[6];
uint8_t event_end;                              // address behind the last one
uint8_t level_on, level_off;                    // for frame_out()
uint8_t first_level;                            // port before the first edge
uint8_t first_wait;                             // capture(): wait left at the first edge
uint8_t watch;                                  // lines to capture
static uint8_t ours;                            // the lines to drive
static uint8_t count, valid, bad, mode;
uint8_t errors;
static uint16_t received;

// timed.asm. In a file of their own on purpose: SDCC looks into a __naked
// function of the same file, misses the registers its assembly uses, and
// keeps live values in them. Of an external one it assumes nothing.
void frame_out(void);
void capture(void);
void delay(uint8_t turns);

static void bus_go(uint8_t ctl)
{
	uint8_t n = 0;

	bus_ctl = ctl;
	bus_fire = 1;
	while (bus_fire)
		if (!--n) {
			errors |= E_BUS;
			return;
		}
}

// Word at 0x05024400 + offset. The caller has set the four data bytes.
static void mailbox_put(uint8_t offset)
{
	bus_a0 = offset;
	bus_a1 = 0x44;
	bus_a2 = 0x02;
	bus_a3 = 0x05;
	bus_go(0x05);
}

static void publish(void)
{
	const __idata uint8_t *p = (const __idata uint8_t *)reply;

	for (uint8_t a = 0x0c; a != 0x18; a += 4) {
		bus_w0 = *p++;
		bus_w1 = *p++;
		bus_w2 = *p++;
		bus_w3 = *p++;
		mailbox_put(a);
	}
	bus_w0 = bad;
	bus_w1 = VERSION;
	bus_w2 = (uint8_t)received;
	bus_w3 = received >> 8;
	mailbox_put(0x18);
	bus_w0 = count;
	bus_w1 = valid;
	bus_w2 = errors;
	bus_w3 = mode;
	mailbox_put(0x08);
}

static const __code uint8_t gcr[32] = {
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0xff, 0x09, 0x0a, 0x0b, 0xff, 0x0d, 0x0e, 0x0f,
	0xff, 0xff, 0x02, 0x03, 0xff, 0x05, 0x06, 0x07,
	0xff, 0x00, 0x08, 0x01, 0xff, 0x04, 0x0c, 0xff,
};

// One line's reply into *out. A run of n bits is a 1 and n-1 zeros of a 21-bit
// code; its first bit is the start and falls out by the mask. The last run
// merges with the idle level when that is high: it is what is missing to 21.
static void decode(uint8_t line, __idata uint16_t *out)
{
	const __idata uint8_t *p = event;
	uint8_t level = line, started = 0, last = 0;
	uint8_t left = 21, need = 6, code = 0, sum = 0;
	uint16_t value = 0;

	if (!(first_level & line))
		return;                                 // not idle: no ESC
	while (left) {
		uint8_t run;

		if ((uint8_t)p == event_end) {
			if (!started)
				return;                 // silent
			run = left;
			if (!level || run > 3)
				goto fail;
		} else {
			uint8_t now = *p++ & line;
			uint8_t time = *p++;

			if (now == level)
				continue;               // another line's edge
			level = now;
			run = last - time;
			last = time;
			if (!started) {
				started = 1;
				continue;
			}
			if (run < 12)
				run = 1;
			else if (run < 20)
				run = 2;
			else if (run < 28)
				run = 3;
			else
				goto fail;
			if (run > left)
				goto fail;
		}
		left -= run;
		code = code << 1 | 1;
		for (;;) {
			if (!--need) {
				uint8_t nibble = gcr[code & 0x1f];

				if (nibble & 0xf0)
					goto fail;
				sum ^= nibble;
				value = value << 4 | nibble;
				need = 5;
			}
			if (!--run)
				break;
			code <<= 1;
		}
	}
	if (sum == 0x0f) {
		*out = value;
		valid |= line;
		return;
	}
fail:
	bad |= line;
}

// F_DUMP: the raw capture for a look from Linux, in the SRAM at 0x05201000: wait left
// at the first edge, bytes of events, first level, 0; then the events.
static void dump(void)
{
	const __idata uint8_t *p = event;
	uint8_t a = 0;

	bus_a0 = 0;
	bus_a1 = 0x10;
	bus_a2 = 0x20;
	bus_a3 = 0x05;
	bus_w0 = first_wait;
	bus_w1 = event_end - (uint8_t)event;
	bus_w2 = first_level;
	bus_w3 = 0;
	bus_go(0x05);
	while ((uint8_t)p < event_end) {
		a += 4;
		bus_a0 = a;                             // not +=: it does not read back
		bus_w0 = *p++;
		bus_w1 = *p++;
		bus_w2 = *p++;                          // may be past the end
		bus_w3 = *p++;
		bus_go(0x05);
	}
}

static void dshot(uint8_t lines, uint8_t flags)
{
	__idata uint16_t *out = reply;
	uint8_t state = arm_state;
	uint8_t stop = state != ARMED;

	if (state == DISARMED)                          // a value of 48 or more?
		stop = ((patterns[5] & patterns[6]) | patterns[0] | patterns[1] |
			patterns[2] | patterns[3] | patterns[4]) & ours;
	level_off = flags & F_INVERTED ? ours : 0;
	level_on = level_off ^ ours;
	for (uint8_t i = 0; i != 16; i++) {
		uint8_t p = patterns[i] & ours;

		if (stop) {                             // 0x0000, inverted 0x000f
			uint8_t q = i >= 12 ? level_off : 0;

			if (p != q)
				errors |= E_STATE;
			p = q;
		}
		pattern[i] = p ^ level_off;
	}
	gpio_out = level_off;
	gpio_dir = ours;
	frame_out();
	watch = lines & ours;
	if (!watch || !level_off)
		return;
	gpio_dir = 0;                                   // every ESC answers
	capture();
	gpio_dir = ours;
	if (flags & F_DUMP)
		dump();
	for (uint8_t line = 0x04; line; line <<= 1) {
		if (watch & line)
			decode(line, out);
		out++;
	}
}

// 19200 baud: 52.1 us or 15625 clocks a bit, 96 a turn of delay(). The rest is
// the code around it, counted by the simulator.
#define BIT_TX  158
#define BIT_RX  158
#define HALF_RX 78

static void serial_send(uint8_t line, uint8_t byte)
{
	uint8_t low = ours & ~line;

	gpio_out = low;
	delay(BIT_TX);
	for (uint8_t i = 8; i; i--) {
		gpio_out = byte & 1 ? ours : low;
		byte >>= 1;
		delay(BIT_TX);
	}
	gpio_out = ours;
	delay(BIT_TX);
}

static uint8_t disarmed(void)
{
	return arm_state == DISARMED;
}

// Send from the SRAM, then receive into it until enough bytes, a gap of about
// 3 ms or, before the first byte, wait times that. The line stays released.
static void serial(uint8_t line, uint8_t wait)
{
	uint16_t to_send = lengths[0] | lengths[1] << 8;
	uint16_t to_receive = lengths[2] | lengths[3] << 8;
	uint16_t patience;

	if (!(line & ours) || line & (line - 1) ||
	    to_send > TX_MAX || to_receive > RX_MAX) {
		errors |= E_MODE;
		return;
	}
	gpio_out = ours;
	if (to_send) {
		gpio_dir = ours;
		delay(BIT_TX);
		for (uint16_t i = 0; i != to_send; i++)
			serial_send(line, tx[i]);
	}
	gpio_dir = ours & ~line;
	while (received != to_receive) {
		uint8_t byte = 0;

		patience = 0;
		while (gpio_in & line) {
			if (++patience != 5000)
				continue;               // 5000 passes: 2.8 ms
			patience = 0;
			if (received || !disarmed() || !wait--)
				return;
		}
		delay(HALF_RX);
		if (gpio_in & line) {
			errors |= E_FRAMING;
			return;
		}
		for (uint8_t i = 8; i; i--) {
			delay(BIT_RX);
			byte >>= 1;
			if (gpio_in & line)
				byte |= 0x80;
		}
		delay(BIT_RX);
		if (!(gpio_in & line)) {
			errors |= E_FRAMING;
			return;
		}
		patience = 0x0e80 + received;
		bus_a0 = (uint8_t)patience;             // one byte of the SRAM
		bus_a1 = patience >> 8;
		bus_a2 = 0x20;
		bus_a3 = 0x05;
		bus_w0 = bus_w1 = bus_w2 = bus_w3 = byte;
		bus_go(0x01);
		received++;
	}
}

// Take the set of lines from word 1. A byte and its inverse, so that what a
// power-on leaves in the mailbox is not taken for one.
static void configure(void)
{
	uint8_t want = lines_wanted;

	if ((want & 0x03) || (want ^ lines_check) != 0xff) {
		errors |= E_CONFIG;
		return;
	}
	if (want == ours)
		return;
	if (ours && arm_state == ARMED)                 // a first set is taken: restart in flight
		errors |= E_CONFIG;
	else
		ours = want;
}

static void clear_results(void)
{
	valid = 0;
	bad = 0;
	received = 0;
	for (uint8_t i = 0; i != 6; i++)
		reply[i] = 0xffff;
}

void main(void)
{
	cmd[0] = 0;                                     // the whole word
	clear_results();
	publish();                                      // version set: alive
	for (;;) {
		uint8_t lines, flags, wait;

		do
			mode = cmd[0];
		while (mode == IDLE);
		lines = cmd[1];
		flags = cmd[2];
		wait = cmd[3];
		cmd[0] = 0;
		clear_results();
		configure();
		if (!ours) {
			errors |= E_CONFIG;             // nothing to drive
		} else if (mode == FRAME) {
			dshot(lines, flags);
		} else if (!disarmed()) {
			errors |= E_STATE;
		} else if (mode == SERIAL) {
			serial(lines, wait);
		} else if (mode == LEVEL) {
			gpio_out = lines & ours;
			gpio_dir = ours;
		} else {
			errors |= E_MODE;
		}
		count++;
		publish();
	}
}
