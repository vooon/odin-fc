// SPDX-License-Identifier: GPL-2.0-or-later

// Package sim runs the dshot-core's 8051 program against modelled hardware and
// counts clocks of 300 MHz. The core is a Synopsys DW8051: its databook's cycle
// table with 8 clocks a cycle gave every one of the instruction times measured
// on the board (2026-12-25), MOVX being 28 clocks there.
package sim

// Bus is everything outside the core.
type Bus interface {
	Code(addr uint16) byte
	Read(addr uint16) byte
	Write(addr uint16, v byte)
	SFRWrite(addr, v byte) // after it was stored
	SFRRead(addr, stored byte) byte
}

type CPU struct {
	RAM    [256]byte
	SFR    [128]byte
	PC     uint16
	Clocks uint64
	MinSP  int // lowest free byte count between SP and the top seen
	Bus    Bus
}

const (
	sSP, sDPL, sDPH = 0x01, 0x02, 0x03
	sPSW, sA, sB    = 0x50, 0x60, 0x70
)

func NewCPU(b Bus) *CPU {
	c := &CPU{Bus: b, MinSP: 255}
	c.SFR[sSP] = 7
	return c
}

func (c *CPU) dptr() uint16 { return uint16(c.SFR[sDPH])<<8 | uint16(c.SFR[sDPL]) }
func (c *CPU) setDPTR(v uint16) {
	c.SFR[sDPH], c.SFR[sDPL] = byte(v>>8), byte(v)
}
func (c *CPU) fetch() byte { v := c.Bus.Code(c.PC); c.PC++; return v }
func (c *CPU) reg(n byte) byte {
	return c.SFR[sPSW]&0x18 + n&7
}
func (c *CPU) parity() {
	p := c.SFR[sA]
	p ^= p >> 4
	p ^= p >> 2
	p ^= p >> 1
	c.SFR[sPSW] = c.SFR[sPSW]&^1 | p&1
}
func (c *CPU) rd(a byte) byte {
	if a < 0x80 {
		return c.RAM[a]
	}
	if a == 0xd0 {
		c.parity()
	}
	return c.Bus.SFRRead(a, c.SFR[a-0x80])
}
func (c *CPU) wr(a, v byte) {
	if a < 0x80 {
		c.RAM[a] = v
		return
	}
	c.SFR[a-0x80] = v
	c.Bus.SFRWrite(a, v)
}
func bitAddr(b byte) (byte, byte) {
	if b < 0x80 {
		return 0x20 + b>>3, 1 << (b & 7)
	}
	return b & 0xf8, 1 << (b & 7)
}
func (c *CPU) bit(b byte) bool { a, m := bitAddr(b); return c.rd(a)&m != 0 }
func (c *CPU) setBit(b byte, v bool) {
	a, m := bitAddr(b)
	x := c.rd(a) &^ m
	if v {
		x |= m
	}
	c.wr(a, x)
}
func (c *CPU) cy() bool { return c.SFR[sPSW]&0x80 != 0 }
func (c *CPU) setCY(v bool) {
	c.SFR[sPSW] &^= 0x80
	if v {
		c.SFR[sPSW] |= 0x80
	}
}
func (c *CPU) push(v byte) {
	c.SFR[sSP]++
	if c.SFR[sSP] == 0 {
		panic("stack overflow")
	}
	c.RAM[c.SFR[sSP]] = v
	c.MinSP = min(c.MinSP, 255-int(c.SFR[sSP]))
}
func (c *CPU) pop() byte { v := c.RAM[c.SFR[sSP]]; c.SFR[sSP]--; return v }
func (c *CPU) rel(take bool) {
	d := int8(c.fetch())
	if take {
		c.PC += uint16(int16(d))
	}
}
func (c *CPU) add(v byte, carry bool) {
	a, k := int(c.SFR[sA]), 0
	if carry && c.cy() {
		k = 1
	}
	r := a + int(v) + k
	p := c.SFR[sPSW] &^ 0xc4
	if r > 255 {
		p |= 0x80
	}
	if a&15+int(v)&15+k > 15 {
		p |= 0x40
	}
	if (a^r)&(int(v)^r)&0x80 != 0 {
		p |= 4
	}
	c.SFR[sPSW], c.SFR[sA] = p, byte(r)
}
func (c *CPU) subb(v byte) {
	a, k := int(c.SFR[sA]), 0
	if c.cy() {
		k = 1
	}
	r := a - int(v) - k
	p := c.SFR[sPSW] &^ 0xc4
	if r < 0 {
		p |= 0x80
	}
	if a&15-int(v)&15-k < 0 {
		p |= 0x40
	}
	if (a^int(v))&(a^r)&0x80 != 0 {
		p |= 4
	}
	c.SFR[sPSW], c.SFR[sA] = p, byte(r)
}

// operand of the regular columns 4 (#), 5 (direct), 6-7 (@Ri), 8-f (Rn)
func (c *CPU) src(op byte) byte {
	switch n := op & 15; {
	case n == 4:
		return c.fetch()
	case n == 5:
		return c.rd(c.fetch())
	case n < 8:
		return c.RAM[c.RAM[c.reg(n&1)]]
	default:
		return c.RAM[c.reg(n)]
	}
}

// pointer to a RAM operand of columns 6-f
func (c *CPU) cell(op byte) *byte {
	if op&15 < 8 {
		return &c.RAM[c.RAM[c.reg(op&1)]]
	}
	return &c.RAM[c.reg(op)]
}

// clocksOf: a cycle for every byte, one more for a jump, and the exceptions.
func clocksOf(op byte) uint64 {
	row, col := op>>4, op&15
	n := 1
	switch {
	case op&0xef == 0xe0, op&0xee == 0xe2:
		return 28 // movx
	case op == 0x84, op == 0xa4: // div, mul
		n = 5
	case op == 0x22, op == 0x32, op == 0x02, op == 0x12: // ret, ljmp, lcall
		n = 4
	case op == 0x73, op == 0x83, op == 0x93, op == 0xa3: // jmp, movc, inc dptr
		n = 3
	case op == 0x10, op == 0x20, op == 0x30, op == 0xd5, row == 11 && col >= 4:
		n = 4 // jbc, jb, jnb, djnz direct, cjne
	case col == 1, op == 0x40, op == 0x50, op == 0x60, op == 0x70, op == 0x80, row == 13 && col >= 8:
		n = 3 // ajmp, acall, short jumps, djnz rn
	case op == 0x75, op == 0x85, op == 0x90, op == 0x43, op == 0x53, op == 0x63:
		n = 3
	case col == 5, col == 4 && row >= 2 && row != 8 && row < 11,
		row == 7 && col >= 6, row == 8 && col >= 6, row == 10 && col >= 6,
		row >= 4 && row <= 6 && col == 2, op == 0x72, op == 0x82, op == 0x92,
		op == 0xa2, op == 0xb2, op == 0xc2, op == 0xd2, op == 0xa0, op == 0xb0,
		op == 0xc0, op == 0xd0:
		n = 2
	}
	return uint64(n) * 8
}

// Step runs one instruction. The bus sees Clocks as of its end.
func (c *CPU) Step() {
	op := c.fetch()
	c.Clocks += clocksOf(op)
	A := &c.SFR[sA]
	row, col := op>>4, op&15
	switch {
	case op == 0x00:
	case col == 1: // ajmp, acall
		t := uint16(op>>5)<<8 | uint16(c.fetch())
		if op&0x10 != 0 {
			c.push(byte(c.PC))
			c.push(byte(c.PC >> 8))
		}
		c.PC = c.PC&0xf800 | t
	case op == 0x02, op == 0x12:
		h := c.fetch()
		l := c.fetch()
		if op == 0x12 {
			c.push(byte(c.PC))
			c.push(byte(c.PC >> 8))
		}
		c.PC = uint16(h)<<8 | uint16(l)
	case op == 0x22, op == 0x32:
		h := c.pop()
		c.PC = uint16(h)<<8 | uint16(c.pop())
	case op == 0x03:
		*A = *A>>1 | *A<<7
	case op == 0x23:
		*A = *A<<1 | *A>>7
	case op == 0x13:
		k := *A&1 != 0
		*A >>= 1
		if c.cy() {
			*A |= 0x80
		}
		c.setCY(k)
	case op == 0x33:
		k := *A&0x80 != 0
		*A <<= 1
		if c.cy() {
			*A |= 1
		}
		c.setCY(k)
	case op == 0x04:
		*A++
	case op == 0x14:
		*A--
	case op == 0x05, op == 0x15:
		a := c.fetch()
		c.wr(a, c.rd(a)+1-byte(row)*2)
	case row == 0 && col >= 6:
		*c.cell(op)++
	case row == 1 && col >= 6:
		*c.cell(op)--
	case op == 0x10:
		b := c.fetch()
		t := c.bit(b)
		if t {
			c.setBit(b, false)
		}
		c.rel(t)
	case op == 0x20:
		t := c.bit(c.fetch())
		c.rel(t)
	case op == 0x30:
		t := c.bit(c.fetch())
		c.rel(!t)
	case op == 0x40:
		c.rel(c.cy())
	case op == 0x50:
		c.rel(!c.cy())
	case op == 0x60:
		c.rel(*A == 0)
	case op == 0x70:
		c.rel(*A != 0)
	case op == 0x80:
		c.rel(true)
	case row == 2 && col >= 4:
		c.add(c.src(op), false)
	case row == 3 && col >= 4:
		c.add(c.src(op), true)
	case row >= 4 && row <= 6 && col >= 2:
		f := func(x, y byte) byte {
			switch row {
			case 4:
				return x | y
			case 5:
				return x & y
			}
			return x ^ y
		}
		switch col {
		case 2:
			a := c.fetch()
			c.wr(a, f(c.rd(a), *A))
		case 3:
			a := c.fetch()
			c.wr(a, f(c.rd(a), c.fetch()))
		default:
			*A = f(*A, c.src(op))
		}
	case op == 0x72, op == 0xa0:
		b := c.bit(c.fetch())
		c.setCY(c.cy() || b == (op == 0x72))
	case op == 0x82, op == 0xb0:
		b := c.bit(c.fetch())
		c.setCY(c.cy() && b == (op == 0x82))
	case op == 0x73:
		c.PC = c.dptr() + uint16(*A)
	case op == 0x74:
		*A = c.fetch()
	case op == 0x75:
		a := c.fetch()
		c.wr(a, c.fetch())
	case row == 7 && col >= 6:
		p := c.cell(op)
		*p = c.fetch()
	case op == 0x83:
		*A = c.Bus.Code(c.PC + uint16(*A))
	case op == 0x93:
		*A = c.Bus.Code(c.dptr() + uint16(*A))
	case op == 0x84:
		b := c.SFR[sB]
		c.SFR[sPSW] &^= 0x84
		if b == 0 {
			c.SFR[sPSW] |= 4
		} else {
			*A, c.SFR[sB] = *A/b, *A%b
		}
	case op == 0x85:
		s := c.fetch()
		c.wr(c.fetch(), c.rd(s))
	case row == 8 && col >= 6:
		c.wr(c.fetch(), *c.cell(op))
	case op == 0x90:
		h := c.fetch()
		c.setDPTR(uint16(h)<<8 | uint16(c.fetch()))
	case op == 0x92:
		c.setBit(c.fetch(), c.cy())
	case op == 0xa2:
		c.setCY(c.bit(c.fetch()))
	case row == 9 && col >= 4:
		c.subb(c.src(op))
	case op == 0xa3:
		c.setDPTR(c.dptr() + 1)
	case op == 0xa4:
		r := uint16(*A) * uint16(c.SFR[sB])
		*A, c.SFR[sB] = byte(r), byte(r>>8)
		c.SFR[sPSW] &^= 0x84
		if r > 255 {
			c.SFR[sPSW] |= 4
		}
	case row == 10 && col >= 6:
		*c.cell(op) = c.rd(c.fetch())
	case op == 0xb2:
		b := c.fetch()
		c.setBit(b, !c.bit(b))
	case op == 0xb3:
		c.setCY(!c.cy())
	case row == 11 && col >= 4:
		var x, y byte
		switch col {
		case 4:
			x, y = *A, c.fetch()
		case 5:
			x, y = *A, c.rd(c.fetch())
		default:
			x = *c.cell(op)
			y = c.fetch()
		}
		c.setCY(x < y)
		c.rel(x != y)
	case op == 0xc0:
		c.push(c.rd(c.fetch()))
	case op == 0xd0:
		v := c.pop()
		c.wr(c.fetch(), v)
	case op == 0xc2:
		c.setBit(c.fetch(), false)
	case op == 0xd2:
		c.setBit(c.fetch(), true)
	case op == 0xc3:
		c.setCY(false)
	case op == 0xd3:
		c.setCY(true)
	case op == 0xc4:
		*A = *A<<4 | *A>>4
	case op == 0xc5:
		a := c.fetch()
		v := c.rd(a)
		c.wr(a, *A)
		*A = v
	case row == 12 && col >= 6:
		p := c.cell(op)
		*A, *p = *p, *A
	case op == 0xd5:
		a := c.fetch()
		v := c.rd(a) - 1
		c.wr(a, v)
		c.rel(v != 0)
	case op == 0xd6, op == 0xd7:
		p := c.cell(op)
		*A, *p = *A&0xf0|*p&15, *p&0xf0|*A&15
	case row == 13 && col >= 8:
		p := c.cell(op)
		*p--
		c.rel(*p != 0)
	case op == 0xe0:
		*A = c.Bus.Read(c.dptr())
	case op == 0xf0:
		c.Bus.Write(c.dptr(), *A)
	case op == 0xe4:
		*A = 0
	case op == 0xf4:
		*A = ^*A
	case row == 14 && col >= 5:
		*A = c.src(op)
	case op == 0xf5:
		c.wr(c.fetch(), *A)
	case row == 15 && col >= 6:
		*c.cell(op) = *A
	default:
		panic("instruction not modelled")
	}
}
