// SPDX-License-Identifier: Apache-2.0

#include "status.hpp"

// Stand still: the heartbeat stops and the record stays for Linux.
void odin::halt(const Fault&) {
    for (;;)
        asm volatile("wfi");
}
