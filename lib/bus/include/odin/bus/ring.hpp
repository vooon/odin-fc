// SPDX-License-Identifier: Apache-2.0
//
// The memory of a topic: a ring of slots with one writer and any number of
// readers. Nobody waits for anybody.
//
// The writer fills a slot that holds no current sample and only then moves
// the head. A reader therefore always finds a finished sample, also when it
// has interrupted the writer in the middle, or when the writer has died
// there. It fails only if the writer went once around the ring meanwhile,
// and notices that from the slot's generation.
//
// Everything is an atomic 64-bit word or made of them, with no pointer: the
// same bytes mean the same at any address and on either core.

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace odin::bus {

static_assert(std::atomic<std::uint64_t>::is_always_lock_free);

// What a topic can carry. The generator makes such types.
template <class T>
concept Message = std::is_trivially_copyable_v<T> && std::is_standard_layout_v<T> &&
                  alignof(T) <= 8;

template <Message T, std::size_t Slots>
class Ring {
    static_assert(Slots >= 2, "one slot is always the writer's");

public:
    using value_type = T;
    static constexpr std::size_t depth = Slots - 1;     // samples a reader can count on

    // Generation of the newest sample; they count from 1.
    std::uint64_t head() const { return head_.load(std::memory_order_acquire); }

    // For the one writer. `generation` is one more than the last.
    void write(std::uint64_t generation, const T& value, std::uint64_t time_us) {
        Slot& slot = slots_[generation % Slots];
        Words words{};
        std::memcpy(words.data(), &value, sizeof value);
        slot.generation.store(0, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        slot.time_us.store(time_us, std::memory_order_relaxed);
        for (std::size_t i = 0; i < words.size(); ++i)
            slot.words[i].store(words[i], std::memory_order_relaxed);
        slot.generation.store(generation, std::memory_order_release);
        head_.store(generation, std::memory_order_release);
    }

    // False if the slot does not hold that generation (any more).
    bool read(std::uint64_t generation, T& value, std::uint64_t& time_us) const {
        const Slot& slot = slots_[generation % Slots];
        if (generation == 0 || slot.generation.load(std::memory_order_acquire) != generation)
            return false;
        Words words;
        const auto time = slot.time_us.load(std::memory_order_relaxed);
        for (std::size_t i = 0; i < words.size(); ++i)
            words[i] = slot.words[i].load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (slot.generation.load(std::memory_order_relaxed) != generation)
            return false;
        std::memcpy(static_cast<void*>(&value), words.data(), sizeof value);
        time_us = time;
        return true;
    }

private:
    using Words = std::array<std::uint64_t, (sizeof(T) + 7) / 8>;
    struct Slot {
        std::atomic<std::uint64_t> generation{0};       // 0: nothing, or being written
        std::atomic<std::uint64_t> time_us{0};
        std::array<std::atomic<std::uint64_t>, (sizeof(T) + 7) / 8> words{};
    };

    alignas(64) std::atomic<std::uint64_t> head_{0};
    std::array<Slot, Slots> slots_{};
};

}  // namespace odin::bus
