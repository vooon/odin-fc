# SPDX-License-Identifier: Apache-2.0
set(BOARD_COMPATIBLE "odin,qemu")
set(BOARD_HAS_THEAD OFF)
set(BOARD_SOURCES ${CMAKE_CURRENT_LIST_DIR}/qemu.cpp)
set(BOARD_EIGEN_SOURCES ${CMAKE_CURRENT_LIST_DIR}/qemu_bus.cpp)
set(BOARD_WIRING lib/bus/test/test.yaml)
set(BOARD_MSG lib/bus/test/msg)
set(BOARD_SRV lib/bus/test/srv)
