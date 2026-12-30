; SPDX-License-Identifier: GPL-2.0-or-later
;
; The loops of the dshot-core whose machine cycles count. Called from dshot_core.c.

	.module	timed
	.optsdcc -mmcs51 --model-small
	.globl	_frame_out, _capture, _delay

GPIO_OUT = 0x1002
GPIO_IN	 = 0x1052
EVENTS	 = 72			; as in dshot_core.c

	.area	CSEG (CODE)

; The core is a DW8051 on 300 MHz: 8 clocks a cycle, nop and mov a,rn 1 cycle,
; djnz rn 3, cjne 4, movx 28 clocks (all measured on GP9, 2026-12-25).

; 16 bits: every line on, lines sending 0 off, the rest off. 372, 364 and 260
; clocks between the writes: 3.32 us a bit, 1.24 us for a 0, 2.45 us for a 1.
; Without the nop before 4$ the analyser showed 3.29 to 3.33, 1.21 to 1.25 and
; 2.42 to 2.46 us.
_frame_out:
	mov	r3, _level_on
	mov	r4, _level_off
	mov	dptr, #GPIO_OUT
	mov	r0, #_pattern
	mov	r7, #16
1$:	mov	a, r3
	movx	@dptr, a
	mov	r6, #13
2$:	djnz	r6, 2$
	nop
	mov	a, @r0
	movx	@dptr, a
	mov	r6, #13
3$:	djnz	r6, 3$
	mov	a, r4
	movx	@dptr, a
	inc	r0
	nop
	mov	r6, #7
4$:	djnz	r6, 4$
	djnz	r7, 1$
	ret

; Edges of the watched lines: port level and time left. A pass is 100 clocks and
; one count, 8 counts a reply bit at DShot300; an edge is 196 clocks and 2
; counts. Waits 256 passes of 92 clocks for the first edge (78 us), then 256
; counts (85 us) from it. Clocks as measured; the loop itself has not yet seen
; a signal on the board.
_capture:
	mov	_first_wait, #0
	mov	dptr, #GPIO_IN
	mov	r0, #_event
	mov	r6, _watch
	movx	a, @dptr
	anl	a, r6
	mov	r5, a
	mov	_first_level, a
	mov	r7, #0
1$:	movx	a, @dptr
	anl	a, r6
	cjne	a, 0x05, 2$
	djnz	r7, 1$
	sjmp	9$
2$:	mov	_first_wait, r7		; passes left when it came
	mov	r7, #0
	sjmp	5$
3$:	movx	a, @dptr
	anl	a, r6
	cjne	a, 0x05, 5$
	nop
	djnz	r7, 3$
	sjmp	9$
5$:	mov	r5, a
	mov	@r0, a
	inc	r0
	mov	@r0, 0x07
	inc	r0
	cjne	r0, #(_event + 2*EVENTS), 6$
	orl	_errors, #0x04
	sjmp	9$
6$:	djnz	r7, 7$
	sjmp	9$
7$:	djnz	r7, 3$
9$:	mov	_event_end, r0
	ret

; 96 clocks or 0.32 us a turn
_delay:
1$:	nop
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	djnz	dpl, 1$
	ret
