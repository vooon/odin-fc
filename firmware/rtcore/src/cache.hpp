// SPDX-License-Identifier: GPL-2.0-or-later
//
// The two cores share no cache. What Linux is to see has to be written back;
// what Linux wrote has to be invalidated before it is read. QEMU has no
// cache and does not notice when one of these is missing.

#pragma once

#include <cstddef>
#include <cstdint>

namespace odin::cache {

inline constexpr std::uintptr_t line = 64;

#if ODIN_HAS_THEAD
#define ODIN_CACHE_OP(name, op)                                                                    \
    inline void name(const volatile void* start, std::size_t size) {                               \
        const auto first = reinterpret_cast<std::uintptr_t>(start);                                \
        for (auto a = first & ~(line - 1); a < first + size; a += line)                            \
            asm volatile(".option push\n.option arch, +xtheadcmo\n" op " %0\n.option pop"          \
                         ::"r"(a) : "memory");                                                     \
        asm volatile(".option push\n.option arch, +xtheadsync\nth.sync.s\n.option pop" ::: "memory"); \
    }
ODIN_CACHE_OP(clean, "th.dcache.cpa")
ODIN_CACHE_OP(invalidate, "th.dcache.ipa")          // loses what shares the lines
#undef ODIN_CACHE_OP
#else
inline void clean(const volatile void*, std::size_t) { asm volatile("fence" ::: "memory"); }
inline void invalidate(const volatile void*, std::size_t) { asm volatile("fence" ::: "memory"); }
#endif

}  // namespace odin::cache
