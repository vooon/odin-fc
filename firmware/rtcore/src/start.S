/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Nothing is assumed about RAM or registers: both keep what an earlier run
   or a power-on left in them. */
	.section .start, "ax"
	.globl _start
_start:
	csrci mstatus, 8
	csrw mie, zero
	.option push
	.option norelax
	la gp, __global_pointer$
	.option pop
	la sp, __stack_top
	la t0, early_trap
	csrw mtvec, t0

#if ODIN_HAS_THEAD
	/* T-Head's own registers, with the values of Sophgo's firmware. */
	li t0, 0x30013
	csrs 0x7c2, t0		/* mcor: invalidate caches and predictors */
	li t0, 0x7f
	csrs 0x7c1, t0		/* mhcr: caches and predictors on */
	li t0, 0x610c
	csrs 0x7c5, t0		/* mhint: prefetch */
#endif
	li t0, 0x2000		/* mstatus.FS = initial: FPU on */
	csrs mstatus, t0
	csrw fcsr, zero

	la t0, __bss_start
	la t1, __bss_end
1:	bgeu t0, t1, 2f
	sd zero, 0(t0)
	addi t0, t0, 8
	j 1b

2:	la s0, __init_array_start
	la s1, __init_array_end
3:	bgeu s0, s1, 4f
	ld t0, 0(s0)
	jalr t0
	addi s0, s0, 8
	j 3b
4:	call main
5:	wfi
	j 5b

	/* A trap before the scheduler runs. */
	.balign 4
early_trap:
	la sp, __stack_top
	csrr a0, mcause
	call freertos_risc_v_application_exception_handler
	j 5b
