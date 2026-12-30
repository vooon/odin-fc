// SPDX-License-Identifier: GPL-2.0-or-later
//
// DShot frames for the program on the 8051 (firmware/dshot-core/SPEC.md) and
// the motor map of a board. No hardware access in here.
//
// The 8051 knows lines, not motors: it puts 16 ready-made port patterns on
// the pins and returns one reply per line. Which motor hangs on which line
// is decided here and nowhere else.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace odin::dshot {

inline constexpr std::size_t line_count = 6;        // PWR_GPIO[18..23]
inline constexpr std::uint16_t value_max = 2047;
inline constexpr std::uint16_t throttle_min = 48;   // below: stop and commands
inline constexpr std::uint16_t no_reply = 0xffff;

// Bit of a line in the port's data byte, as everywhere in the interface.
constexpr std::uint8_t line_bit(std::size_t line) {
    return static_cast<std::uint8_t>(1u << (2 + line));
}

// Never defined: a map that reaches one of these does not compile, and the
// compiler names the reason.
void error_no_such_line();
void error_two_motors_on_one_line();

// Motor number (index, from 0) to line (0 is PWR_GPIO_18). Checked when the
// program is compiled.
template <std::size_t N>
class MotorMap {
    static_assert(N >= 1 && N <= line_count);

public:
    consteval explicit MotorMap(std::array<std::uint8_t, N> lines) : lines_(lines) {
        unsigned used = 0;
        for (auto line : lines) {
            if (line >= line_count)
                error_no_such_line();
            if (used & line_bit(line))
                error_two_motors_on_one_line();
            used |= line_bit(line);
        }
    }

    static constexpr std::size_t size() { return N; }
    constexpr std::uint8_t line(std::size_t motor) const { return lines_[motor]; }

    // The lines the 8051 is to drive (word 1 of its interface).
    constexpr std::uint8_t mask() const {
        std::uint8_t m = 0;
        for (auto line : lines_)
            m |= line_bit(line);
        return m;
    }

private:
    std::array<std::uint8_t, N> lines_;
};

// 11 bits of value, telemetry request, checksum. Bidirectional DShot inverts
// the checksum here; the levels on the wire are inverted by the 8051.
constexpr std::uint16_t frame(std::uint16_t value, bool telemetry, bool bidirectional) {
    if (value > value_max)
        value = 0;                                  // nonsense stops the motor
    const unsigned v = value << 1 | (telemetry ? 1u : 0u);
    unsigned sum = (v ^ v >> 4 ^ v >> 8) & 0xf;
    if (bidirectional)
        sum ^= 0xf;
    return static_cast<std::uint16_t>(v << 4 | sum);
}

using Patterns = std::array<std::uint8_t, 16>;

// Frames in motor order to port patterns, first bit on the wire first.
template <std::size_t N>
constexpr Patterns patterns(const MotorMap<N>& map, const std::array<std::uint16_t, N>& frames) {
    Patterns out{};
    for (std::size_t motor = 0; motor < N; ++motor)
        for (std::size_t bit = 0; bit < out.size(); ++bit)
            if (frames[motor] >> (15 - bit) & 1)
                out[bit] |= line_bit(map.line(motor));
    return out;
}

// Replies come in line order; this gives them in motor order.
template <std::size_t N>
constexpr std::array<std::uint16_t, N>
by_motor(const MotorMap<N>& map, const std::array<std::uint16_t, line_count>& by_line) {
    std::array<std::uint16_t, N> out{};
    for (std::size_t motor = 0; motor < N; ++motor)
        out[motor] = by_line[map.line(motor)];
    return out;
}

// Electrical period in microseconds from a reply, whose check the 8051 has
// verified: 3 bits exponent, 9 bits mantissa, 4 bits check. A stopped motor
// answers with the longest period, 65408.
constexpr std::optional<std::uint32_t> period_us(std::uint16_t reply) {
    if (reply == no_reply)
        return std::nullopt;
    const std::uint32_t value = reply >> 4;
    return (value & 0x1ff) << (value >> 9);
}

}  // namespace odin::dshot
