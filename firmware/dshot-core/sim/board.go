// SPDX-License-Identifier: GPL-2.0-or-later

package sim

// ClockNS is a clock of 300 MHz.
const ClockNS = 10.0 / 3

type portWrite struct {
	Clock    uint64
	Out, Dir byte
}

// Board: SRAM, mailbox, the port's byte 2 and the bus-access registers.
type Board struct {
	CPU      *CPU
	SRAM     [0x2000]byte
	Mail     [32]byte
	Out, Dir byte
	Log      []portWrite
	// Lines gives the level of released lines; nil means all high.
	Lines    func(clock uint64) byte
	busy     int
	Reads    []uint64 // clocks of the reads of the port
	BusStuck bool
}

func NewBoard(program []byte) *Board {
	b := &Board{}
	copy(b.SRAM[:], program)
	b.CPU = NewCPU(b)
	return b
}

func (b *Board) Code(a uint16) byte { return b.SRAM[a&0xfff] }

func (b *Board) Read(a uint16) byte {
	switch {
	case a == 0x1052:
		b.Reads = append(b.Reads, b.CPU.Clocks)
		in := byte(0xfc)
		if b.Lines != nil {
			in = b.Lines(b.CPU.Clocks)
		}
		return b.Out&b.Dir | in&^b.Dir
	case a >= 0x4400 && a < 0x4420:
		return b.Mail[a&31]
	}
	panic("read outside the modelled registers")
}

func (b *Board) Write(a uint16, v byte) {
	switch {
	case a == 0x1002:
		b.Out = v
	case a == 0x1006:
		b.Dir = v
	case a >= 0x4400 && a < 0x4420: // the rest of the word becomes zero
		w := a & 28
		clear(b.Mail[w : w+4])
		b.Mail[a&31] = v
		return
	default:
		panic("write outside the modelled registers")
	}
	b.Log = append(b.Log, portWrite{b.CPU.Clocks, b.Out, b.Dir})
}

func (b *Board) SFRRead(a, v byte) byte {
	if a >= 0xf4 && a <= 0xfb {
		panic("bus address or data register read back")
	}
	if a == 0xf2 && v != 0 {
		if b.busy > 0 {
			b.busy--
		} else if !b.BusStuck {
			b.CPU.SFR[0x72] = 0
			return 0
		}
	}
	return v
}

func (b *Board) SFRWrite(a, v byte) {
	if a != 0xf2 || v != 1 || b.BusStuck {
		return
	}
	s := b.CPU.SFR[:]
	addr := uint32(s[0x78]) | uint32(s[0x79])<<8 | uint32(s[0x7a])<<16 | uint32(s[0x7b])<<24
	var mem []byte
	switch {
	case addr >= 0x05200000 && addr < 0x05202000:
		mem = b.SRAM[addr&0x1ffc:][:4]
	case addr >= 0x05024400 && addr < 0x05024420:
		mem = b.Mail[addr&28:][:4]
		b.busy = 1 // polls that still see it busy, as measured; none for the SRAM
	default:
		panic("bus access outside the modelled memory")
	}
	switch s[0x73] {
	case 5:
		copy(mem, s[0x74:0x78])
	case 1:
		mem[addr&3] = s[0x74+addr&3]
	default:
		panic("bus access of an unknown kind")
	}
}

// Until runs until done or the limit of clocks, and reports done.
func (b *Board) Until(limit uint64, done func() bool) bool {
	for end := b.CPU.Clocks + limit; b.CPU.Clocks < end; b.CPU.Step() {
		if done() {
			return true
		}
	}
	return false
}
