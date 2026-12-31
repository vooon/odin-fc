// SPDX-License-Identifier: Apache-2.0
//
// Self-test, second part: the topic bus on FreeRTOS, and Eigen on its
// messages. The tasks have different priorities, so that readers interrupt
// the writer in the middle of a sample.

#include <atomic>

#include "odin/eigen.hpp"
#include "odin/node/commander.hpp"
#include "odin/node/control.hpp"
#include "odin/node/imu.hpp"
#include "qemu_bus.hpp"
#include "status.hpp"
#include "task.hpp"

namespace {

using namespace odin;

constinit Task<1024> imu, control, commander;
std::atomic<std::uint32_t> published, woken, polled, calls;

std::uint64_t now_us() { return xTaskGetTickCount() * (1'000'000 / configTICK_RATE_HZ); }

void check(bool good, const char* what) {
    if (!good)
        odin_assert_failed(what, 0);
}

// The lowest priority, and never idle: whoever runs interrupts it.
void imu_run(void*) {
    auto& ports = node::imu::attitude;
    msg::Attitude a;
    const Eigen::Quaternionf step(Eigen::AngleAxisf(0.01f, Eigen::Vector3f::UnitZ()));
    for (;;) {
        ++a.count;
        view(a.q) = (view(a.q) * step).normalized();
        view(a.rate) = view(a.q) * Eigen::Vector3f(1, 0, 0);
        ports.publish(a, now_us());
        published = published + 1;
    }
}

void look(const bus::Sample<msg::Attitude>& s, std::uint64_t& last) {
    const auto& a = s.data;
    check(a.count >= last, "bus: samples out of order");
    last = a.count;
    // A mixed sample would have a rate that does not belong to its turn.
    const Eigen::Vector3f want = view(a.q).toRotationMatrix().col(0);
    check((view(a.rate) - want).norm() < 1e-5f, "bus: torn sample");
}

void control_run(void*) {
    std::uint64_t last = 0;
    std::uint32_t changes = 0;
    node::control::signal.attach();
    for (;;) {
        if (node::control::signal.wait(1000))
            woken = woken + 1;
        if (const auto s = node::control::attitude.update())
            look(*s, last);
        while (const auto in = node::control::set_mode.next(now_us()))
            node::control::set_mode.reply(*in, bus::Status::done, {++changes, in->body.mode, {}}, now_us());
        // Let the others run: the writer would wake this task for ever.
        vTaskDelay(1);
    }
}

void commander_run(void*) {
    std::uint64_t last = 0;
    node::commander::signal.attach();
    for (std::uint8_t mode = 0;; ++mode) {
        const auto number = node::commander::set_mode.call({mode, {}}, now_us());
        check(number.has_value(), "bus: no free call");
        for (;;) {
            node::commander::signal.wait(5000);
            // At a tick, wherever the writer is: there must be a sample.
            const auto s = node::commander::attitude.latest();
            check(s.has_value() || !published, "bus: no sample");
            if (s) {
                look(*s, last);
                polled = polled + 1;
            }
            if (const auto r = node::commander::set_mode.poll(now_us())) {
                check(r->number == *number && r->status == bus::Status::done && r->body.mode == mode,
                      "bus: wrong answer");
                calls = calls + 1;
                break;
            }
        }
    }
}

}  // namespace

void bus_test_start() {
    imu.start("imu", 1, imu_run);
    control.start("control", 3, control_run);
    commander.start("commander", 2, commander_run);
}

BusTest bus_test_result() { return {published, woken, polled, calls}; }
