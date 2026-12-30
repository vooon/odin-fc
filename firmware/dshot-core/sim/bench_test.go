// SPDX-License-Identifier: GPL-2.0-or-later

package sim

import (
	"encoding/binary"
	"math"
	"testing"
)

// The raw capture (flag 2): delay and bit length read from it.
func TestBenchDump(t *testing.T) {
	r := newRig(t)
	for _, delay := range []float64{20e3, 30e3, 45e3} {
		for _, bit := range []float64{2587, 2667, 2747} {
			r.attach([6]esc{answer(withCheck(0xfff), delay, bit, 0)})
			r.run(500_000, modeFrame, 4, 3, 0)
			d := r.SRAM[0x1000:]
			n := int(d[1])
			// zero speed, 0xfff0: 18 bits from the second edge to the last falling one
			gotDelay := float64(256-int(d[0])) * 92 * ClockNS
			first, last := d[5], d[4+n-1]
			got := float64(first-last) * 100 * ClockNS
			t.Logf("delay %.0f read %.0f, bit %.0f: %d edges over %.0f ns, valid %x value %x",
				delay, gotDelay, bit, n/2, got, r.Mail[9], binary.LittleEndian.Uint16(r.Mail[12:]))
			if r.Mail[9] != 4 || math.Abs(gotDelay-delay) > 1500 {
				t.Error("off")
			}
		}
	}
}
