// SPDX-License-Identifier: GPL-2.0-or-later
//
// protos-r1, our first board (SG2002).

#pragma once

#include <cstdint>

#include "odin/dshot.hpp"

namespace odin::board {

inline constexpr std::uintptr_t clint_base = 0x74000000;
inline constexpr std::uint32_t timer_hz = 25'000'000;   // of the time CSR

// Motor 1 to 4 on PWR_GPIO_18, 21, 22, 23 (SoC pins 51, 54, 55, 56). Lines 1
// and 2 are UART3 or two more outputs and are not driven here.
inline constexpr dshot::MotorMap<4> motors({0, 3, 4, 5});

}  // namespace odin::board
