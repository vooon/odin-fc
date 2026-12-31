// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstdint>

struct BusTest {
    std::uint32_t published, woken, polled, calls;
    bool good() const { return published > 1000 && woken > 100 && polled > 100 && calls > 100; }
};

void bus_test_start();
BusTest bus_test_result();
