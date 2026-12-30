// SPDX-License-Identifier: GPL-2.0-or-later
//
// What the firmware tells about itself, at the start of the shared memory
// (0x8ff00000). This core is the only writer. Provisional: the messages
// between the cores are not designed yet.
//
// A reader must not trust the magic alone, RAM keeps it over a restart: a
// firmware that runs is one whose heartbeat moves.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace odin {

struct BuildInfo {
    std::array<char, 16> magic;                     // "ODIN-FC-BUILD"
    std::array<char, 64> version;                   // git describe
    std::array<char, 32> board;                     // device tree compatible
    std::uint64_t commit_time;                      // seconds since 1970
    std::uint64_t reserved;
};
static_assert(sizeof(BuildInfo) == 128);

enum class Stage : std::uint32_t { reset = 0, main = 1, scheduler = 2, running = 3 };
enum class FaultKind : std::uint32_t {
    none = 0,
    exception = 1,
    interrupt = 2,                                  // one nobody asked for
    assertion = 3,
    stack_overflow = 4,
};

struct Fault {
    FaultKind kind;
    std::uint32_t reserved;
    std::uint64_t mcause;
    std::uint64_t mepc;
    std::uint64_t mtval;
    std::uint64_t time;                             // time CSR
    std::array<char, 16> task;
    std::array<char, 72> text;                      // of an assertion
};
static_assert(sizeof(Fault) == 128);

struct Status {
    static constexpr std::uint32_t magic_value = 0x4346444f;    // "ODFC"
    static constexpr std::uint32_t layout_value = 1;

    std::uint32_t magic;
    std::uint32_t layout;
    Stage stage;
    std::uint32_t heartbeat;
    std::uint32_t motor_lines;                      // the board's, as DShot port bits
    std::array<std::uint32_t, 11> reserved;
    Fault fault;                                    // offset 0x40
    BuildInfo build;                                // offset 0xc0
};
static_assert(offsetof(Status, fault) == 0x40 && offsetof(Status, build) == 0xc0);
static_assert(sizeof(Status) == 0x140);

extern const BuildInfo build_info;

void status_init();                                 // clears the block first
void status_stage(Stage stage);
void status_heartbeat();

[[noreturn]] void fault(FaultKind kind, std::uint64_t mcause, const char* text);

// Of the board, after a fault has been recorded. Does not return.
[[noreturn]] void halt(const Fault& fault);

}  // namespace odin
