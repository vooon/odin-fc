// SPDX-License-Identifier: GPL-2.0-or-later
//
// Everything here is checked by the compiler: if it builds, it passes.

#include "odin/dshot.hpp"

using namespace odin::dshot;

namespace {

// Frames: known values, and what the 8051 takes for a stop frame.
static_assert(frame(0, false, false) == 0x0000);
static_assert(frame(0, false, true) == 0x000f);
static_assert(frame(1046, false, false) == 0x82c6);
static_assert(frame(1046, false, true) == 0x82c9);
static_assert(frame(2047, true, false) == 0xffff);
static_assert(frame(2048, false, false) == 0x0000);

// Straight and crossed maps.
constexpr MotorMap<4> straight({0, 1, 2, 3});
constexpr MotorMap<4> crossed({0, 3, 4, 5});
static_assert(straight.mask() == 0x3c);
static_assert(crossed.mask() == 0xe4);

// One motor at a time: only its line moves, and the frame reads back from it.
template <std::size_t N>
constexpr bool round_trip(const MotorMap<N>& map) {
    for (std::size_t motor = 0; motor < N; ++motor) {
        std::array<std::uint16_t, N> frames{};
        frames[motor] = frame(1046, true, true);
        std::uint16_t back = 0;
        for (auto p : patterns(map, frames)) {
            if (p & ~line_bit(map.line(motor)))
                return false;
            back = static_cast<std::uint16_t>(back << 1 | (p != 0));
        }
        if (back != frames[motor])
            return false;
    }
    return true;
}
static_assert(round_trip(straight) && round_trip(crossed));
static_assert(round_trip(MotorMap<6>({5, 4, 3, 2, 1, 0})));

// The 8051 lets values below 48 pass while disarmed and looks at the first
// seven patterns to tell; the same test here.
constexpr bool has_throttle(const Patterns& p) {
    return ((p[5] & p[6]) | p[0] | p[1] | p[2] | p[3] | p[4]) != 0;
}
constexpr bool threshold() {
    for (std::uint16_t v = 0; v <= value_max; ++v)
        if (has_throttle(patterns(MotorMap<1>({2}), {frame(v, false, true)})) != (v >= throttle_min))
            return false;
    return true;
}
static_assert(threshold());

static_assert(by_motor(crossed, {10, 11, 12, 13, 14, 15}) ==
              std::array<std::uint16_t, 4>{10, 13, 14, 15});

static_assert(!period_us(no_reply));
static_assert(period_us(0xfff0) == 65408);
static_assert(period_us(0x2640) == 200);            // exponent 1, mantissa 100

}  // namespace
