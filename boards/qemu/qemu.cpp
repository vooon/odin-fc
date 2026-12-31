// SPDX-License-Identifier: Apache-2.0
//
// Self-test under QEMU. tests/qemu.sh puts the number of the test into
// memory, and stale data everywhere the firmware does not load.

#include <array>
#include <cstdint>

#include "qemu_bus.hpp"
#include "status.hpp"
#include "task.hpp"

namespace {

void put(const char* text) {
    while (*text)
        *reinterpret_cast<volatile char*>(0x10000000) = *text++;
}

void put(std::uint64_t value) {
    std::array<char, 19> out{'0', 'x'};
    for (std::size_t i = 0; i < 16; ++i)
        out[2 + i] = "0123456789abcdef"[value >> (60 - 4 * i) & 15];
    put(out.data());
}

[[noreturn]] void quit(unsigned code) {
    *reinterpret_cast<volatile std::uint32_t*>(0x100000) = code ? code << 16 | 0x3333 : 0x5555;
    for (;;) {
    }
}

enum Test : std::uint32_t { run = 0, illegal_instruction = 1, out_of_bounds = 2, stack_overflow = 3 };

constinit odin::Task<512> fpu_a, fpu_b, judge;
std::array<volatile std::uint32_t, 2> rounds;
volatile std::size_t beyond = 7;

// Two tasks of one priority share the core by time slices, in the middle of
// arithmetic. If the FPU registers were not kept per task, the sums differ.
void fpu_run(void* argument) {
    const auto n = reinterpret_cast<std::uintptr_t>(argument);
    const double step = n ? 0.5 : 0.25;
    for (;;) {
        double sum = 0;
        for (int i = 0; i < 100000; ++i) {
            sum += step;
            asm volatile("" : "+f"(sum));
        }
        if (sum != step * 100000)
            odin_assert_failed("FPU registers mixed up", 0);
        rounds[n] = rounds[n] + 1;
    }
}

[[gnu::noinline]] std::uint64_t eat_stack(std::uint64_t n) {
    std::array<volatile std::uint64_t, 32> a;
    a[n % 32] = n;
    if (n == 0)
        taskYIELD();
    return (n ? eat_stack(n - 1) : 0) + a[n % 32];
}

void judge_run(void*) {
    switch (*reinterpret_cast<volatile std::uint32_t*>(0x8ff01000)) {
    case illegal_instruction:
        asm volatile(".word 0");
        break;
    case out_of_bounds:
        rounds[beyond] = 0;
        break;
    case stack_overflow:
        eat_stack(14);
        break;
    default:
        break;
    }
    const auto start = xTaskGetTickCount();
    vTaskDelay(pdMS_TO_TICKS(1000));
    const auto& status = *reinterpret_cast<const volatile odin::Status*>(0x8ff00000);
    const std::uint32_t beats = status.heartbeat;
    put("ticks ");
    put(xTaskGetTickCount() - start);
    put(" heartbeat ");
    put(beats);
    put(" rounds ");
    put(rounds[0]);
    put(" ");
    put(rounds[1]);
    const BusTest bus = bus_test_result();
    put(" bus ");
    put(bus.published);
    put(" ");
    put(bus.woken);
    put(" ");
    put(bus.polled);
    put(" ");
    put(bus.calls);
    const bool good = beats >= 9 && beats <= 12 && rounds[0] && rounds[1] && bus.good();
    put(good ? "\nPASS\n" : "\nFAIL\n");
    quit(good ? 0 : 1);
}

}  // namespace

void selftest_start() {
    fpu_a.start("fpu-a", 1, fpu_run, reinterpret_cast<void*>(0));
    fpu_b.start("fpu-b", 1, fpu_run, reinterpret_cast<void*>(1));
    bus_test_start();
    judge.start("judge", 4, judge_run);
}

void odin::halt(const Fault& fault) {
    put("FAULT kind ");
    put(static_cast<std::uint64_t>(fault.kind));
    put(" mcause ");
    put(fault.mcause);
    put(" mepc ");
    put(fault.mepc);
    put(" task ");
    put(fault.task.data());
    put(" text ");
    put(fault.text.data());
    put("\n");
    quit(2);
}
