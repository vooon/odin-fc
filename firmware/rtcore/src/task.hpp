// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>

#include "FreeRTOS.h"
#include "task.h"

namespace odin {

// A task with its memory. One static object per task.
template <std::size_t StackWords>
class Task {
public:
    void start(const char* name, UBaseType_t priority, TaskFunction_t run, void* argument = nullptr) {
        xTaskCreateStatic(run, name, StackWords, argument, priority, stack_.data(), &control_);
    }

private:
    alignas(16) std::array<StackType_t, StackWords> stack_;
    StaticTask_t control_;
};

}  // namespace odin
