# SPDX-License-Identifier: Apache-2.0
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
  -O2 -g -fno-pie -fno-stack-protector -ffunction-sections -fdata-sections -Wall -Wextra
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
target_compile_options(freertos PRIVATE -ffreestanding)

# The tests of the library are static assertions: compiling them runs them.
add_library(dshot_test OBJECT ${TOP}/lib/dshot/test/dshot_test.cpp)
target_include_directories(dshot_test PRIVATE ${TOP}/lib/dshot/include)
target_compile_options(dshot_test PRIVATE -ffreestanding)

# The topic bus of a board that has a wiring file. BOARD_WIRING is a file,
# BOARD_MSG and BOARD_SRV are directories, seen from the top one.
if(BOARD_WIRING)
  set(bus_options)
  foreach(dir msg ${BOARD_MSG})
    list(APPEND bus_options --msg ${dir})
  endforeach()
  foreach(dir ${BOARD_SRV})
    list(APPEND bus_options --srv ${dir})
  endforeach()
  file(GLOB bus_inputs CONFIGURE_DEPENDS ${TOP}/msg/*.msg ${TOP}/tools/busgen/python/odin_busgen/*.py)
  foreach(dir ${BOARD_MSG} ${BOARD_SRV})
    file(GLOB more CONFIGURE_DEPENDS ${TOP}/${dir}/*.msg ${TOP}/${dir}/*.srv)
    list(APPEND bus_inputs ${more})
  endforeach()
  set(bus_dir ${CMAKE_CURRENT_BINARY_DIR}/bus)
  add_custom_command(OUTPUT ${bus_dir}/stamp
    COMMAND uv run -q --locked --project tools/busgen odin-busgen cpp ${BOARD_WIRING} ${bus_options}
      --program rtcore -o ${bus_dir}
    COMMAND ${CMAKE_COMMAND} -E touch ${bus_dir}/stamp
    DEPENDS ${TOP}/${BOARD_WIRING} ${TOP}/tools/busgen/uv.lock ${bus_inputs}
    WORKING_DIRECTORY ${TOP} VERBATIM)
  add_custom_target(bus_headers DEPENDS ${bus_dir}/stamp)
endif()

add_executable(rtcore
  src/start.S src/main.cpp src/status.cpp src/tick.cpp ${BOARD_SOURCES})
add_library(includes INTERFACE)
target_include_directories(includes INTERFACE
  src ${BOARD_DIR} ${TOP}/lib/dshot/include ${TOP}/lib/bus/include ${TOP}/lib/math/include
  ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR}/bus)
target_include_directories(includes SYSTEM INTERFACE ${TOP}/third_party/eigen)
target_compile_options(rtcore PRIVATE -ffreestanding -Werror)
target_link_libraries(rtcore PRIVATE includes)

# What uses Eigen: it needs the headers of the whole standard library, which
# -ffreestanding refuses. Its code calls no more than the string functions,
# the maths and __assert_fail (status.cpp).
if(BOARD_EIGEN_SOURCES)
  add_library(eigen_code OBJECT ${BOARD_EIGEN_SOURCES})
  target_compile_options(eigen_code PRIVATE -Werror)
  target_link_libraries(eigen_code PRIVATE includes freertos)
  target_link_libraries(rtcore PRIVATE eigen_code)
  add_dependencies(eigen_code bus_headers)
endif()
target_link_libraries(rtcore PRIVATE freertos -Wl,--start-group -lc -lm -lgcc -Wl,--end-group)
target_link_options(rtcore PRIVATE
  -nostdlib -static -no-pie -Wl,--gc-sections -Wl,--build-id=none -Wl,--fatal-warnings
  -Wl,--no-warn-rwx-segments
  -Wl,-T,${TOP}/boards/memory.ld -Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/link.ld
  -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/rtcore.map)
set_target_properties(rtcore PROPERTIES
  SUFFIX .elf LINK_DEPENDS "${TOP}/boards/memory.ld;${CMAKE_CURRENT_SOURCE_DIR}/link.ld")
add_dependencies(rtcore dshot_test)
if(TARGET bus_headers)
  add_dependencies(rtcore bus_headers)
endif()
add_custom_command(TARGET rtcore POST_BUILD
  COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:rtcore> rtcore.bin
  COMMAND ${CMAKE_SIZE} $<TARGET_FILE:rtcore>)
# For build.sh, which packs the FIT.
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/board.txt "${BOARD_COMPATIBLE}\n")
