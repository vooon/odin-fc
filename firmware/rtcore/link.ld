/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Included after the board's memory.ld. */
ENTRY(_start)
SECTIONS {
	.text : {
		KEEP(*(.start))
		*(.text .text.*)
	} > RAM
	.rodata : ALIGN(64) {
		KEEP(*(.build_info))
		*(.rodata .rodata.* .srodata .srodata.*)
		. = ALIGN(8);
		__init_array_start = .;
		KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
		KEEP(*(.init_array))
		__init_array_end = .;
	} > RAM
	.data : ALIGN(64) {
		*(.data .data.*)
		__global_pointer$ = . + 0x800;
		*(.sdata .sdata.*)
		*(.got .got.*)
		. = ALIGN(8);
	} > RAM
	.bss (NOLOAD) : ALIGN(64) {
		__bss_start = .;
		*(.sbss .sbss.*)
		*(.bss .bss.*)
		*(COMMON)
		. = ALIGN(8);
		__bss_end = .;
	} > RAM
	/* main() until the scheduler starts, interrupts afterwards. */
	.stack (NOLOAD) : ALIGN(16) {
		. += 16K;
		__stack_top = .;
		__freertos_irq_stack_top = .;
	} > RAM
	__ram_used_end = .;
	.shared (NOLOAD) : { KEEP(*(.shared)) } > SHARED
	/DISCARD/ : { *(.eh_frame*) *(.comment) *(.note*) *(.gnu.*) }
}
