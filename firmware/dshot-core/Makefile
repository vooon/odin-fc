# SPDX-License-Identifier: GPL-2.0-or-later
# dshot-core firmware for the SG2002's 8051. Fedora prefixes SDCC's tools.
SDCC := $(firstword $(shell command -v sdcc sdcc-sdcc))
SDAS := $(firstword $(shell command -v sdas8051 sdcc-sdas8051))
CFLAGS := -mmcs51 --model-small --std-c23 --opt-code-speed --iram-size 256 \
	  --code-size 0x0c00 --xram-size 0 --Werror

build/dshot_core.bin: build/dshot_core.ihx
	objcopy -I ihex -O binary $< $@
	@ls -l $@ | awk '{print "code bytes:", $$5}'

build/dshot_core.ihx: dshot_core.c timed.asm Makefile
	mkdir -p build
	$(SDAS) -plosgff build/timed.rel timed.asm
	$(SDCC) $(CFLAGS) -c -o build/dshot_core.rel dshot_core.c
	$(SDCC) $(CFLAGS) -o build/dshot_core.ihx build/dshot_core.rel build/timed.rel

test: build/dshot_core.bin
	cd sim && go test -count=1 -v .

clean:
	rm -rf build

.PHONY: test clean
