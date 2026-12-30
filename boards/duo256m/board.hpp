// SPDX-License-Identifier: GPL-2.0-or-later
//
// Milk-V Duo 256M (SG2002), the wired prototype.

#pragma once

#include <cstdint>

#include "odin/dshot.hpp"

namespace odin::board {

inline constexpr std::uintptr_t clint_base = 0x74000000;
inline constexpr std::uint32_t timer_hz = 25'000'000;   // of the time CSR

// Motor 1 to 4 on PWR_GPIO_18 to 21, header pins GP9, GP4, GP5, GP8. Not wired
// like this yet: GP4 and GP5 still carry the console, GP8 and GP9 the IMU.
inline constexpr dshot::MotorMap<4> motors({0, 1, 2, 3});

}  // namespace odin::board
