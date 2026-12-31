// SPDX-License-Identifier: Apache-2.0
//
// Wakes a node on Linux: a flag and a futex. A wake that comes before the
// wait is kept, several are one. The futex is not the private kind, so that
// the same code serves in memory shared by processes.

#pragma once

#include <linux/futex.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdint>

namespace odin::bus {

class Signal {
public:
    // For the node's thread, before its first look at its topics.
    void attach() {}

    void notify() {
        if (pending_.exchange(1, std::memory_order_release) == 0)
            syscall(SYS_futex, &pending_, FUTEX_WAKE, 1, nullptr, nullptr, 0);
    }

    // False if nothing came in that time.
    bool wait(std::uint64_t timeout_us) {
        timespec until;
        clock_gettime(CLOCK_MONOTONIC, &until);
        const std::uint64_t ns = static_cast<std::uint64_t>(until.tv_nsec) + timeout_us % 1'000'000 * 1000;
        until.tv_sec += static_cast<time_t>(timeout_us / 1'000'000 + ns / 1'000'000'000);
        until.tv_nsec = static_cast<long>(ns % 1'000'000'000);
        for (;;) {
            if (pending_.exchange(0, std::memory_order_acquire))
                return true;
            if (syscall(SYS_futex, &pending_, FUTEX_WAIT_BITSET, 0, &until, nullptr,
                        FUTEX_BITSET_MATCH_ANY) < 0 && errno == ETIMEDOUT)
                return pending_.exchange(0, std::memory_order_acquire);
        }
    }

private:
    std::atomic<std::uint32_t> pending_{0};
    static_assert(sizeof(std::atomic<std::uint32_t>) == 4);
};

}  // namespace odin::bus
