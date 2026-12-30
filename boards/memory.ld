/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The 2 MB at the top of the 256 MB that Linux and U-Boot leave alone. The
   start is fixed by the first-stage loader and checked by U-Boot. */
MEMORY {
	RAM (rwx)   : ORIGIN = 0x8fe00000, LENGTH = 1M
	SHARED (rw) : ORIGIN = 0x8ff00000, LENGTH = 1M
}
