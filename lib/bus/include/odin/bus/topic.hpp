// SPDX-License-Identifier: Apache-2.0
//
// The ends of a topic. The generator gives each node its own; an end belongs
// to one task or thread. No function here waits, and time is always an
// argument, in microseconds of a clock that does not jump.

#pragma once

#include <algorithm>
#include <optional>

#include "odin/bus/ring.hpp"

namespace odin::bus {

template <class T>
struct Sample {
    T data;
    std::uint64_t time_us;                          // when it was published
    std::uint64_t missed;                           // samples lost to this reader before it
};

constexpr std::uint64_t elapsed(std::uint64_t now, std::uint64_t then) {
    return now > then ? now - then : 0;
}

// `Signal` wakes a node; see signal_linux.hpp and signal_freertos.hpp.
template <class Ring, class Signal, std::size_t Wakes>
class Writer {
public:
    constexpr Writer(Ring& ring, std::array<Signal*, Wakes> wakes) : ring_(ring), wakes_(wakes) {}
    Writer(const Writer&) = delete;

    void publish(const typename Ring::value_type& value, std::uint64_t now_us) {
        // Its own count: the one in the ring may be memory others can write.
        ring_.write(++generation_, value, now_us);
        for (Signal* signal : wakes_)
            signal->notify();
    }

private:
    Ring& ring_;
    std::array<Signal*, Wakes> wakes_;
    std::uint64_t generation_ = 0;
};

// Reader of a state: the newest value counts. With MinIntervalUs, update()
// gives at most one sample per interval.
template <class Ring, std::uint64_t MinIntervalUs = 0>
class StateReader {
public:
    using value_type = typename Ring::value_type;
    constexpr explicit StateReader(const Ring& ring) : ring_(ring) {}
    StateReader(const StateReader&) = delete;

    // The newest value, seen before or not; nothing if there never was one.
    std::optional<Sample<value_type>> latest() {
        // More than one try only if the writer was faster than the copy. The
        // bound is for memory that never becomes consistent.
        for (int tries = 0; tries < 4; ++tries) {
            Sample<value_type> out;
            const auto head = ring_.head();
            if (head == 0)
                return std::nullopt;
            if (ring_.read(head, out.data, out.time_us)) {
                out.missed = head > seen_ + 1 && seen_ ? head - seen_ - 1 : 0;
                seen_ = head;
                return out;
            }
        }
        return std::nullopt;
    }

    // The newest value if it was not seen before.
    std::optional<Sample<value_type>> update()
        requires(MinIntervalUs == 0)
    {
        return ring_.head() == seen_ ? std::nullopt : latest();
    }
    std::optional<Sample<value_type>> update(std::uint64_t now_us)
        requires(MinIntervalUs > 0)
    {
        if (ring_.head() == seen_ || (seen_ && elapsed(now_us, last_us_) < MinIntervalUs))
            return std::nullopt;
        auto out = latest();
        if (out)
            last_us_ = now_us;
        return out;
    }

private:
    const Ring& ring_;
    std::uint64_t seen_ = 0;
    std::uint64_t last_us_ = 0;
};

// Reader of a queue: every sample in order. One that falls behind loses the
// oldest and is told how many.
template <class Ring>
class QueueReader {
public:
    using value_type = typename Ring::value_type;
    constexpr explicit QueueReader(const Ring& ring) : ring_(ring) {}
    QueueReader(const QueueReader&) = delete;

    std::optional<Sample<value_type>> next() {
        for (int tries = 0; tries < 4; ++tries) {
            Sample<value_type> out;
            const auto head = ring_.head();
            if (head < next_)
                return std::nullopt;
            const auto oldest = head > Ring::depth ? head - Ring::depth + 1 : 1;
            const auto generation = std::max(next_, oldest);
            if (ring_.read(generation, out.data, out.time_us)) {
                out.missed = generation - next_;
                next_ = generation + 1;
                return out;
            }
        }
        return std::nullopt;
    }

private:
    const Ring& ring_;
    std::uint64_t next_ = 1;
};

}  // namespace odin::bus
