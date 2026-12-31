// SPDX-License-Identifier: Apache-2.0

#include "status.hpp"

#include "FreeRTOS.h"
#include "task.h"

#include "board.hpp"
#include "build_info.inc"
#include "cache.hpp"
#include "csr.hpp"

namespace odin {

namespace {

[[gnu::section(".shared"), gnu::aligned(64)]] constinit Status status{};

template <std::size_t N>
constexpr std::array<char, N> text_field(const char* text) {
    std::array<char, N> out{};
    for (std::size_t i = 0; text && i + 1 < N && text[i]; ++i)
        out[i] = text[i];
    return out;
}

}  // namespace

[[gnu::section(".build_info"), gnu::used]] constinit const BuildInfo build_info{
    .magic = text_field<16>("ODIN-FC-BUILD"),
    .version = text_field<64>(ODIN_VERSION),
    .board = text_field<32>(ODIN_BOARD),
    .commit_time = ODIN_COMMIT_TIME,
    .reserved = 0,
};

void status_init() {
    status = Status{
        .magic = Status::magic_value,
        .layout = Status::layout_value,
        .stage = Stage::main,
        .heartbeat = 0,
        .motor_lines = board::motors.mask(),
        .reserved = {},
        .fault = {},
        .build = build_info,
    };
    cache::clean(&status, sizeof status);
}

void status_stage(Stage stage) {
    status.stage = stage;
    cache::clean(&status, 64);
}

void status_heartbeat() {
    status.heartbeat = status.heartbeat + 1;
    cache::clean(&status, 64);
}

void fault(FaultKind kind, std::uint64_t mcause, const char* text) {
    csr::interrupts_off();
    const char* task = nullptr;
    if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
        task = pcTaskGetName(nullptr);
    status.fault = Fault{
        .kind = kind,
        .reserved = 0,
        .mcause = mcause,
        .mepc = csr::mepc(),
        .mtval = csr::mtval(),
        .time = csr::time(),
        .task = text_field<16>(task),
        .text = text_field<72>(text),
    };
    cache::clean(&status, sizeof status);
    halt(status.fault);
}

}  // namespace odin

extern "C" void odin_assert_failed(const char* file, int) {
    odin::fault(odin::FaultKind::assertion, 0, file);
}

// Of assert(), which Eigen uses for its checks.
extern "C" void __assert_fail(const char* expression, const char*, int, const char*) {
    odin::fault(odin::FaultKind::assertion, 0, expression);
}

extern "C" void vApplicationStackOverflowHook(TaskHandle_t, char*) {
    odin::fault(odin::FaultKind::stack_overflow, 0, nullptr);
}

// The standard library's bounds checks end here.
namespace std {
[[noreturn]] void __glibcxx_assert_fail(const char*, int, const char*, const char* condition) noexcept {
    odin::fault(odin::FaultKind::assertion, 0, condition);
}
}  // namespace std
