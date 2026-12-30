// SPDX-License-Identifier: GPL-2.0-or-later
//
// Firmware of the real-time core. So far it starts, keeps a heartbeat and
// records its faults; it touches no pin and no peripheral but its timer.

#include "status.hpp"
#include "task.hpp"

#if ODIN_SELFTEST
void selftest_start();
#endif

namespace {

constinit odin::Task<512> heartbeat;

void heartbeat_run(void*) {
    odin::status_stage(odin::Stage::running);
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        odin::status_heartbeat();
        xTaskDelayUntil(&last, pdMS_TO_TICKS(100));
    }
}

}  // namespace

int main() {
    odin::status_init();
    heartbeat.start("heartbeat", 1, heartbeat_run);
#if ODIN_SELFTEST
    selftest_start();
#endif
    odin::status_stage(odin::Stage::scheduler);
    vTaskStartScheduler();
    odin_assert_failed("scheduler returned", 0);
}
