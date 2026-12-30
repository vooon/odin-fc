// SPDX-License-Identifier: GPL-2.0-or-later
//
// The kernel's tick from the core's timer, and the traps.

#include <cstdint>

#include "FreeRTOS.h"
#include "task.h"

#include "board.hpp"
#include "csr.hpp"
#include "status.hpp"

extern "C" void freertos_risc_v_trap_handler();

namespace {

constexpr std::uint64_t period = odin::board::timer_hz / configTICK_RATE_HZ;
constexpr std::uint64_t timer_interrupt = 1ull << 63 | 7;
std::uint64_t next_tick;

void set_compare(std::uint64_t when) {
    auto* const reg = reinterpret_cast<volatile std::uint32_t*>(odin::board::clint_base + 0x4000);
    reg[1] = 0xffffffff;                            // no match between the halves
    reg[0] = static_cast<std::uint32_t>(when);
    reg[1] = static_cast<std::uint32_t>(when >> 32);
}

}  // namespace

// Called by the kernel just before the first task.
extern "C" void vPortSetupTimerInterrupt() {
    next_tick = odin::csr::time() + period;
    set_compare(next_tick);
    odin::csr::trap_handler(freertos_risc_v_trap_handler);
    odin::csr::timer_interrupt_on();
}

extern "C" void freertos_risc_v_application_interrupt_handler(std::uint64_t mcause) {
    if (mcause != timer_interrupt)
        odin::fault(odin::FaultKind::interrupt, mcause, nullptr);
    next_tick += period;
    set_compare(next_tick);
    if (xTaskIncrementTick() != pdFALSE)
        vTaskSwitchContext();
}

extern "C" void freertos_risc_v_application_exception_handler(std::uint64_t mcause) {
    odin::fault(odin::FaultKind::exception, mcause, nullptr);
}
