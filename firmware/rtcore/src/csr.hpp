// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstdint>

namespace odin::csr {

#define ODIN_CSR_READER(name)                                                                      \
    inline std::uint64_t name() {                                                                  \
        std::uint64_t v;                                                                           \
        asm volatile("csrr %0, " #name : "=r"(v));                                                 \
        return v;                                                                                  \
    }
ODIN_CSR_READER(time)
ODIN_CSR_READER(mepc)
ODIN_CSR_READER(mtval)
#undef ODIN_CSR_READER

inline void interrupts_off() { asm volatile("csrci mstatus, 8" ::: "memory"); }
inline void timer_interrupt_on() { asm volatile("csrs mie, %0" ::"r"(1ul << 7)); }
inline void trap_handler(void (*handler)()) { asm volatile("csrw mtvec, %0" ::"r"(handler)); }

}  // namespace odin::csr
