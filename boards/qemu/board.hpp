// SPDX-License-Identifier: GPL-2.0-or-later
//
// QEMU's riscv64 virt machine with a C906, for tests without a board.

#pragma once

#include <cstdint>

#include "odin/dshot.hpp"

namespace odin::board {

inline constexpr std::uintptr_t clint_base = 0x02000000;
inline constexpr std::uint32_t timer_hz = 10'000'000;   // of the time CSR

// No motors; the map of protos-r1, so that the crossed case is the one built.
inline constexpr dshot::MotorMap<4> motors({0, 3, 4, 5});

}  // namespace odin::board
