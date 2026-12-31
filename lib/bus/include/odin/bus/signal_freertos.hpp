// SPDX-License-Identifier: Apache-2.0
//
// Wakes a node on FreeRTOS: the notification of its task. Several wakes are
// one. Not to be used from an interrupt handler.

#pragma once

#include <atomic>
#include <cstdint>

#include "FreeRTOS.h"
#include "task.h"

namespace odin::bus {

class Signal {
public:
    // For the node's task, before its first look at its topics: what is
    // published earlier wakes nobody, but the look finds it.
    void attach() { task_.store(xTaskGetCurrentTaskHandle(), std::memory_order_release); }

    void notify() {
        if (const auto task = task_.load(std::memory_order_acquire))
            xTaskNotifyGive(task);
    }

    // False if nothing came in that time, which is rounded up to a tick.
    bool wait(std::uint64_t timeout_us) {
        constexpr std::uint64_t tick_us = 1'000'000 / configTICK_RATE_HZ;
        return ulTaskNotifyTake(pdTRUE, static_cast<TickType_t>((timeout_us + tick_us - 1) / tick_us)) != 0;
    }

private:
    std::atomic<TaskHandle_t> task_{nullptr};
};

}  // namespace odin::bus
