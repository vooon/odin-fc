# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.30)
project(odin-rtcore C CXX ASM)

set(BOARD "" CACHE STRING "Directory name under boards/")
set(ODIN_VERSION "unknown" CACHE STRING "Version, from build.sh")
set(ODIN_COMMIT_TIME "0" CACHE STRING "Time of the commit, seconds since 1970")

get_filename_component(TOP ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
set(BOARD_DIR ${TOP}/boards/${BOARD})
if(NOT BOARD OR NOT EXISTS ${BOARD_DIR}/board.cmake)
  message(FATAL_ERROR "BOARD must name a directory under boards/")
endif()
set(BOARD_SOURCES src/halt.cpp)
include(${BOARD_DIR}/board.cmake)

set(KERNEL ${TOP}/third_party/freertos-kernel)
set(PORT ${KERNEL}/portable/GCC/RISC-V)
if(NOT EXISTS ${KERNEL}/tasks.c)
  message(FATAL_ERROR "FreeRTOS is missing: git submodule update --init")
endif()

file(CONFIGURE OUTPUT build_info.inc CONTENT
"#define ODIN_VERSION \"${ODIN_VERSION}\"
#define ODIN_BOARD \"${BOARD_COMPATIBLE}\"
#define ODIN_COMMIT_TIME ${ODIN_COMMIT_TIME}
")

# No misaligned accesses and none of T-Head's instructions but the cache ones:
# both depend on control bits nobody here sets.
add_compile_options(
  -march=rv64gc -mabi=lp64d -mtune=thead-c906 -mcmodel=medany -mstrict-align
  -O2 -g -ffreestanding -fno-pie -ffunction-sections -fdata-sections -Wall -Wextra
  $<$<COMPILE_LANGUAGE:CXX>:-std=c++26>
  $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
  $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
  $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
add_compile_definitions(_GLIBCXX_ASSERTIONS
  ODIN_HAS_THEAD=$<BOOL:${BOARD_HAS_THEAD}>
  ODIN_SELFTEST=$<STREQUAL:${BOARD},qemu>)

add_library(freertos OBJECT
  ${KERNEL}/tasks.c ${KERNEL}/queue.c ${KERNEL}/list.c ${PORT}/port.c ${PORT}/portASM.S)
target_include_directories(freertos PUBLIC
  src ${KERNEL}/include ${PORT} ${PORT}/chip_specific_extensions/RISCV_no_extensions)
# The port's assembly does not read FreeRTOSConfig.h: without this it silently
# leaves the FPU registers out of the context switch. The self-test checks it.
target_compile_definitions(freertos PUBLIC configENABLE_FPU=1)

# The tests of the library are static assertions: compiling them runs them.
add_library(dshot_test OBJECT ${TOP}/lib/dshot/test/dshot_test.cpp)
target_include_directories(dshot_test PRIVATE ${TOP}/lib/dshot/include)

add_executable(rtcore
  src/start.S src/main.cpp src/status.cpp src/tick.cpp ${BOARD_SOURCES})
target_include_directories(rtcore PRIVATE
  src ${BOARD_DIR} ${TOP}/lib/dshot/include ${CMAKE_CURRENT_BINARY_DIR})
target_compile_options(rtcore PRIVATE -Werror)
target_link_libraries(rtcore PRIVATE freertos -Wl,--start-group -lc -lm -lgcc -Wl,--end-group)
target_link_options(rtcore PRIVATE
  -nostdlib -static -no-pie -Wl,--gc-sections -Wl,--build-id=none -Wl,--fatal-warnings
  -Wl,--no-warn-rwx-segments
  -Wl,-T,${TOP}/boards/memory.ld -Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/link.ld
  -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/rtcore.map)
set_target_properties(rtcore PROPERTIES
  SUFFIX .elf LINK_DEPENDS "${TOP}/boards/memory.ld;${CMAKE_CURRENT_SOURCE_DIR}/link.ld")
add_dependencies(rtcore dshot_test)
add_custom_command(TARGET rtcore POST_BUILD
  COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:rtcore> rtcore.bin
  COMMAND ${CMAKE_SIZE} $<TARGET_FILE:rtcore>)
# For build.sh, which packs the FIT.
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/board.txt "${BOARD_COMPATIBLE}\n")
