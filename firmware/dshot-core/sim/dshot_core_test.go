// SPDX-License-Identifier: GPL-2.0-or-later

package sim

import (
	"bytes"
	"encoding/binary"
	"math"
	"math/bits"
	"math/rand/v2"
	"os"
	"testing"
)

const (
	modeFrame, modeSerial, modeLevel = 1, 2, 3
	armed, disarmed                  = 0xa5, 0x5a
	eState, eMode, eOverflow         = 1, 2, 4
	eBus, eFraming, eConfig          = 8, 16, 32
)

var gcr = [16]uint32{0x19, 0x1b, 0x12, 0x13, 0x1d, 0x15, 0x16, 0x17, 0x1a, 0x09, 0x0a, 0x0b, 0x1e, 0x0d, 0x0e, 0x0f}

type rig struct {
	*Board
	t testing.TB
}

func newRig(t testing.TB) *rig {
	p, err := os.ReadFile("../build/dshot_core.bin")
	if err != nil {
		t.Fatal(err, "(run make first)")
	}
	r := &rig{NewBoard(p), t}
	for i := range r.CPU.RAM { // random after power-on
		r.CPU.RAM[i] = byte(rand.Uint32())
	}
	for i := range r.Mail {
		r.Mail[i] = byte(rand.Uint32())
	}
	if !r.Until(200000, func() bool { return r.Mail[25] == 2 && r.Mail[8] == 0 && r.Mail[0] == 0 }) {
		t.Fatal("did not start")
	}
	r.Until(20000, func() bool { return false })
	copy(r.Mail[4:], []byte{0, 0xfc, 0x03, 0}) // state unknown, all lines ours
	return r
}

// run gives a command and returns the clocks from it to the counter's change.
func (r *rig) run(limit uint64, c0, c1, c2, c3 byte) uint64 {
	r.t.Helper()
	n := r.Mail[8]
	r.Log, r.Reads = nil, nil
	start := r.CPU.Clocks
	copy(r.Mail[0:], []byte{c0, c1, c2, c3})
	if !r.Until(limit, func() bool { return r.Mail[8] != n }) {
		r.t.Fatalf("command %d not finished after %d clocks, pc %#x", c0, limit, r.CPU.PC)
	}
	if r.Mail[8] != n+1 || r.Mail[0] != 0 {
		r.t.Fatal("counter or command word wrong")
	}
	return r.CPU.Clocks - start
}

func (r *rig) reply(k int) uint16 { return binary.LittleEndian.Uint16(r.Mail[12+2*k:]) }

func withCheck(v uint16) uint16 { v &= 0xfff; return v<<4 | (v^v>>4^v>>8^15)&15 }

// esc is one reply: levels over time in ns from the end of the frame.
type esc struct {
	edges []float64 // the line starts high and toggles at each
}

func answer(v uint16, delay, bit, jitter float64) esc {
	var code uint32
	for i := 3; i >= 0; i-- {
		code = code<<5 | gcr[v>>(4*i)&15]
	}
	code |= 1 << 20 // the start
	var e esc
	low := false
	for i := range 21 {
		if code>>(20-i)&1 != 0 {
			low = !low
			e.edges = append(e.edges, delay+bit*float64(i)+jitter*(2*rand.Float64()-1))
		}
	}
	if low {
		e.edges = append(e.edges, delay+bit*21)
	}
	return e
}

func (e esc) level(t float64) bool {
	high := true
	for _, x := range e.edges {
		if t < x {
			break
		}
		high = !high
	}
	return high
}

// attach plays the replies from the moment the lines are released.
func (r *rig) attach(escs [6]esc) {
	r.Lines = func(now uint64) byte {
		var t0 uint64
		for _, w := range r.Log {
			if w.Dir == 0 {
				t0 = w.Clock
			}
		}
		var in byte
		for k, e := range escs {
			if e.level(float64(now-t0) * ClockNS) {
				in |= 4 << k
			}
		}
		return in
	}
}

func TestFrame(t *testing.T) {
	r := newRig(t)
	r.Mail[4] = armed
	for _, inverted := range []byte{0, 1} {
		for range 50 {
			var want [6]uint16
			for k := range want {
				want[k] = uint16(rand.Uint32())
			}
			for i := range 16 {
				r.SRAM[0xc00+i] = 0
				for k, w := range want {
					r.SRAM[0xc00+i] |= byte(w>>(15-i)&1) << (2 + k)
				}
			}
			r.run(60000, modeFrame, 0, inverted, 0)
			var idle byte
			if inverted != 0 {
				idle = 0xfc
			}
			w := r.Log[len(r.Log)-48:]
			var got [6]uint16
			for i := range 16 {
				b := w[3*i:]
				if b[0].Out != idle^0xfc || b[2].Out != idle || b[0].Dir != 0xfc {
					t.Fatalf("bit %d: levels %x %x %x", i, b[0].Out, b[1].Out, b[2].Out)
				}
				if b[1].Clock-b[0].Clock != 372 || b[2].Clock-b[1].Clock != 364 || i < 15 && w[3*i+3].Clock-b[2].Clock != 260 {
					t.Fatal("bit timing", b[1].Clock-b[0].Clock, b[2].Clock-b[1].Clock, w[3*i+3].Clock-b[2].Clock)
				}
				for k := range got {
					got[k] = got[k]<<1 | uint16((b[1].Out^idle)>>(2+k)&1)
				}
			}
			if got != want {
				t.Fatalf("got %x want %x", got, want)
			}
		}
	}
	n := len(r.Log)
	r.Until(10_000_000, func() bool { return false })
	if len(r.Log) != n {
		t.Fatal("port written without a command")
	}
}

func TestReplies(t *testing.T) {
	r := newRig(t)
	for lines := 1; lines <= 6; lines++ {
		const rounds = 1500
		var good, wrong, over int
		var worst, sum uint64
		for range rounds {
			mask, want := byte(0), [6]uint16{}
			for _, k := range rand.Perm(6)[:lines] {
				mask |= 4 << k
			}
			var escs [6]esc
			for k := range escs { // all answer, only some are watched
				want[k] = withCheck(uint16(rand.Uint32()))
				escs[k] = answer(want[k], 24e3+9e3*rand.Float64(), 2667*(0.94+0.12*rand.Float64()), 100)
			}
			r.attach(escs)
			n := r.run(500_000, modeFrame, mask, 1, 0)
			sum += n
			worst = max(worst, n)
			if r.Mail[10]&eOverflow != 0 {
				over++
			}
			for k := range escs {
				ok := r.Mail[9]>>(2+k)&1 != 0
				switch {
				case mask>>(2+k)&1 == 0:
					if ok || r.reply(k) != 0xffff {
						t.Fatal("a line not asked for was reported")
					}
				case ok && r.reply(k) == want[k]:
					good++
				case ok:
					wrong++
				}
			}
		}
		t.Logf("%d lines: %6d of %6d good, %d wrong value passed as good; cycle mean %.0f us, worst %.0f us",
			lines, good, rounds*lines, wrong, float64(sum)/rounds*ClockNS/1e3, float64(worst)*ClockNS/1e3)
		if lines <= 2 && good != rounds*lines {
			t.Error("replies lost")
		}
	}
	t.Log("stack bytes never used:", r.CPU.MinSP)
}

func TestBadLines(t *testing.T) {
	r := newRig(t)
	want := withCheck(0x5a3)
	for range 300 {
		var escs [6]esc
		escs[0] = answer(want, 30e3, 2667, 50)
		escs[1] = answer(want^1, 30e3, 2667, 50) // wrong check
		escs[2] = esc{}                          // silent
		escs[3] = esc{edges: []float64{0}}       // held low
		r.attach(escs)
		r.run(500_000, modeFrame, 0x3c, 1, 0)
		if r.Mail[9] != 4 || r.Mail[24] != 8 || r.reply(0) != want || r.reply(1) != 0xffff {
			t.Fatalf("valid %x bad %x replies %x %x", r.Mail[9], r.Mail[24], r.reply(0), r.reply(1))
		}
	}
}

// Every set of lines: ours alone are driven, sent on and read; an invalid set,
// or another one while armed, changes nothing.
func TestLines(t *testing.T) {
	config := func(r *rig, state, lines byte) { copy(r.Mail[4:], []byte{state, lines, ^lines, 0}) }
	all := [6]uint16{0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff}
	reply := withCheck(0x5a3)
	var escs [6]esc
	for k := range escs {
		escs[k] = answer(reply, 30e3, 2667, 0)
	}
	for n := 1; n < 64; n++ {
		lines := byte(n << 2)
		r := newRig(t)
		r.setFrames(all)
		r.attach(escs)
		config(r, armed, lines) // the first set is taken while armed too
		r.run(500_000, modeFrame, 0xfc, 1, 0)
		for _, w := range r.Log {
			if w.Out&^lines != 0 || w.Dir&^lines != 0 {
				t.Fatalf("lines %#x: out %#x dir %#x", lines, w.Out, w.Dir)
			}
		}
		if last := r.Log[len(r.Log)-1]; last.Dir != lines || last.Out != lines {
			t.Fatalf("lines %#x at rest: out %#x dir %#x", lines, last.Out, last.Dir)
		}
		if r.Mail[9] != lines || r.Mail[24] != 0 || r.Mail[10] != 0 {
			t.Fatalf("lines %#x: valid %#x bad %#x errors %#x", lines, r.Mail[9], r.Mail[24], r.Mail[10])
		}
		other := lines ^ 0x14
		config(r, armed, other)
		r.run(500_000, modeFrame, 0, 1, 0)
		if r.Dir != lines || r.Mail[10] != eConfig {
			t.Fatalf("lines %#x changed to %#x while armed, errors %#x", lines, r.Dir, r.Mail[10])
		}
		if other != 0 {
			config(r, disarmed, other)
			r.run(500_000, modeFrame, 0, 1, 0)
			if r.Dir != other {
				t.Fatalf("lines %#x not changed to %#x when disarmed: %#x", lines, other, r.Dir)
			}
		}
	}
	for _, mode := range []byte{modeFrame, modeSerial, modeLevel} { // not configured: port untouched
		r := newRig(t)
		for a := range 256 {
			for _, b := range []int{a, 0, 0xff, a ^ 0xfe, a ^ 0x7f, ^a & 0xff} {
				if a&3 == 0 && b == ^a&0xff && a != 0 {
					continue // a valid one
				}
				for _, state := range []byte{0, armed, disarmed} {
					copy(r.Mail[4:], []byte{state, byte(a), byte(b), 0})
					r.run(60000, mode, 0xfc, 1, 0)
					if len(r.Log) != 0 || r.Mail[10]&eConfig == 0 {
						t.Fatalf("lines %#x check %#x taken", a, b)
					}
				}
			}
		}
	}
}

// Noise on every line: always an end, in bounded time, and no wild access
// (the board model panics on one).
func TestNoise(t *testing.T) {
	r := newRig(t)
	var worst uint64
	valid := 0
	for i := range 3000 {
		p := uint32(1 + i%60)
		level := byte(0xfc)
		r.Lines = func(uint64) byte {
			if rand.Uint32N(60) < p {
				level ^= byte(rand.Uint32()) & 0xfc
			}
			return level
		}
		worst = max(worst, r.run(500_000, modeFrame, byte(rand.Uint32())|4, 1, 0))
		valid += bits.OnesCount8(r.Mail[9])
	}
	t.Logf("worst %.0f us; noise taken for a reply %d times; stack bytes never used %d", float64(worst)*ClockNS/1e3, valid, r.CPU.MinSP)
}

func TestBusStuck(t *testing.T) {
	r := newRig(t)
	r.BusStuck = true
	r.Log = nil
	copy(r.Mail[0:], []byte{modeFrame, 0, 0, 0})
	r.Until(1_000_000, func() bool { return false })
	if len(r.Log) < 48 {
		t.Fatal("no frame")
	}
	r.BusStuck = false
	r.Mail[8] = 1 // that frame's count could not be written
	r.run(500_000, modeFrame, 0, 0, 0)
	if r.Mail[10] != eBus {
		t.Fatalf("errors %x", r.Mail[10])
	}
}

// setFrames puts one frame per line into the exchange area.
func (r *rig) setFrames(f [6]uint16) {
	for i := range 16 {
		r.SRAM[0xc00+i] = 0
		for k, w := range f {
			r.SRAM[0xc00+i] |= byte(w>>(15-i)&1) << (2 + k)
		}
	}
}

// sent decodes the frame on the wire.
func (r *rig) sent(idle byte) (f [6]uint16) {
	w := r.Log[len(r.Log)-48:]
	for i := range 16 {
		for k := range f {
			f[k] = f[k]<<1 | uint16((w[3*i+1].Out^idle)>>(2+k)&1)
		}
	}
	return f
}

// Every state byte with throttle values around the limit, on one line among
// harmless ones: throttle leaves only when armed, commands not when unknown.
func TestStates(t *testing.T) {
	frame := func(v uint16, inverted bool) uint16 {
		x := v << 1
		c := x ^ x>>4 ^ x>>8
		if inverted {
			c = ^c
		}
		return x<<4 | c&15
	}
	r := newRig(t)
	for state := range 256 {
		for _, v := range []uint16{0, 1, 47, 48, 63, 64, 128, 256, 512, 1024, 2047} {
			for _, inverted := range []bool{false, true} {
				var flags, idle byte
				if inverted {
					flags, idle = 1, 0xfc
				}
				var give, stop [6]uint16
				for k := range give {
					give[k], stop[k] = frame(uint16(k), inverted), frame(0, inverted)
				}
				give[(state+int(v))%6] = frame(v, inverted)
				r.setFrames(give)
				want := stop
				if state == armed || state == disarmed && v < 48 {
					want = give
				}
				r.Mail[4] = byte(state)
				r.run(60000, modeFrame, 0, flags, 0)
				if got := r.sent(idle); got != want {
					t.Fatalf("state %#x value %d: sent %x want %x", state, v, got, want)
				}
			}
		}
	}
	if r.Mail[10] != eState {
		t.Fatalf("errors %x", r.Mail[10])
	}
	r = newRig(t) // a stop frame is no error in any state
	r.setFrames([6]uint16{15, 15, 15, 15, 15, 15})
	for state := range 256 {
		r.Mail[4] = byte(state)
		r.run(60000, modeFrame, 0, 1, 0)
	}
	if r.Mail[10] != 0 {
		t.Fatal("stop frame reported")
	}
}

func TestRefused(t *testing.T) {
	r := newRig(t)
	for _, mode := range []byte{modeSerial, modeLevel} {
		for a := range 256 {
			if a == disarmed {
				continue
			}
			r.Mail[4] = byte(a)
			copy(r.Mail[28:], []byte{4, 0, 4, 0})
			r.run(500_000, mode, 4, 0, 0)
			if len(r.Log) != 0 || r.Mail[10] != eState {
				t.Fatalf("flag %#x: port written or not refused", a)
			}
		}
	}
	r.Mail[4] = disarmed
	r.run(500_000, modeLevel, 0xfc, 0, 0)
	if r.Out != 0xfc || r.Dir != 0xfc {
		t.Fatal("level not set when disarmed")
	}
}

// uartLevel is the line while bytes are sent with the given bit time.
func uartLevel(data []byte, t, bit float64) bool {
	if t < 0 {
		return true
	}
	i := int(t / bit)
	if i/10 >= len(data) {
		return true
	}
	switch b := i % 10; b {
	case 0:
		return false
	case 9:
		return true
	default:
		return data[i/10]>>(b-1)&1 != 0
	}
}

func TestSerial(t *testing.T) {
	const bit float64 = 1e9 / 19200
	for _, clock := range []float64{0.97, 1, 1.03} {
		for _, k := range []int{0, 3, 5} {
			r := newRig(t)
			r.Mail[4] = disarmed
			out, in := make([]byte, 258), make([]byte, 259)
			for i := range out {
				out[i] = byte(rand.Uint32())
			}
			for i := range in {
				in[i] = byte(rand.Uint32())
			}
			copy(r.SRAM[0xd00:], out)
			line := byte(4) << k
			r.Lines = func(now uint64) byte { // answers 1 ms after the release
				last := r.Log[len(r.Log)-1]
				lv := byte(0xfc)
				if last.Dir&line == 0 && !uartLevel(in, float64(now-last.Clock)*ClockNS-1e6, bit*clock) {
					lv &^= line
				}
				return lv
			}
			copy(r.Mail[28:], []byte{2, 1, 3, 1})
			r.run(200_000_000, modeSerial, line, 0, 10)
			// receive as AM32's bootloader does: middle of each bit
			at := func(ns float64) byte {
				var o byte = 0xfc
				for _, w := range r.Log {
					if float64(w.Clock)*ClockNS > ns {
						break
					}
					o = w.Out
				}
				return o
			}
			var got []byte
			for i := 0; i < len(r.Log); i++ {
				if r.Log[i].Out&line != 0 {
					continue
				}
				if o := r.Log[i].Out; o != 0xfc&^line {
					t.Fatalf("other lines moved: %x", o)
				}
				t0 := float64(r.Log[i].Clock) * ClockNS
				var v byte
				for b := range 8 {
					if at(t0+bit*clock*(1.5+float64(b)))&line != 0 {
						v |= 1 << b
					}
				}
				if at(t0+bit*clock*9.5)&line == 0 {
					t.Fatal("stop bit")
				}
				got = append(got, v)
				if len(got) == 2 && clock == 1 && k == 0 {
					var first float64
					for _, w := range r.Log {
						if w.Out&line == 0 {
							first = float64(w.Clock) * ClockNS
							break
						}
					}
					t.Logf("sent byte %.1f us, nominal %.1f", (t0-first)/1e3, bit*10/1e3)
					var at []float64 // of the last received byte: start check, 8 bits, stop
					for _, x := range r.Reads[len(r.Reads)-10:] {
						at = append(at, math.Round(float64(x-r.Reads[len(r.Reads)-11])*ClockNS/bit*100)/100)
					}
					t.Log("sampling points in bits from the start edge:", at)
				}
				for i+1 < len(r.Log) && float64(r.Log[i+1].Clock)*ClockNS < t0+bit*9.2 {
					i++
				}
			}
			if !bytes.Equal(got, out) {
				t.Fatalf("clock %.2f line %d: %d bytes sent, wrong", clock, k, len(got))
			}
			n := binary.LittleEndian.Uint16(r.Mail[26:])
			if int(n) != len(in) || !bytes.Equal(r.SRAM[0xe80:0xe80+len(in)], in) || r.Mail[10] != 0 {
				t.Fatalf("clock %.2f line %d: received %d, errors %x", clock, k, n, r.Mail[10])
			}
		}
	}
}

func TestSerialEnds(t *testing.T) {
	r := newRig(t)
	r.Mail[4] = disarmed
	copy(r.Mail[28:], []byte{0, 0, 4, 0})
	n := r.run(200_000_000, modeSerial, 4, 0, 3)
	t.Logf("no answer, wait 3: %.1f ms", float64(n)*ClockNS/1e6)
	copy(r.Mail[28:], []byte{0, 0, 4, 0})
	r.Mail[0] = modeSerial
	copy(r.Mail[0:], []byte{modeSerial, 4, 0, 255})
	r.Until(1_000_000, func() bool { return false })
	c := r.Mail[8]
	r.Mail[4] = armed // while it waits
	if !r.Until(3_000_000, func() bool { return r.Mail[8] != c }) {
		t.Fatal("does not give up when armed")
	}
	r.Mail[4] = disarmed
	for _, bad := range [][5]byte{{0, 0, 0, 0, 0}, {12, 0, 0, 0, 0}, {4, 0xff, 0xff, 0, 0}, {4, 0, 0, 0x81, 1}} {
		copy(r.Mail[28:], bad[1:])
		r.run(500_000, modeSerial, bad[0], 0, 0)
		if r.Mail[10]&eMode == 0 || len(r.Log) != 0 {
			t.Fatalf("%v accepted", bad)
		}
	}
}
