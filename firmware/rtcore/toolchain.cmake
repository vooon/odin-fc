# SPDX-License-Identifier: GPL-2.0-or-later
# GCC 16.2 of the build container. It is a Linux toolchain: used freestanding,
# with only the string functions and the maths of its musl linked in.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR riscv64)
if(DEFINED ENV{ODIN_TOOLCHAIN_LINUX_GCC16})
  set(prefix $ENV{ODIN_TOOLCHAIN_LINUX_GCC16}/bin/riscv64-linux-)
else()
  set(prefix riscv64-linux-)
endif()
set(CMAKE_C_COMPILER ${prefix}gcc)
set(CMAKE_CXX_COMPILER ${prefix}g++)
set(CMAKE_ASM_COMPILER ${prefix}gcc)
set(CMAKE_OBJCOPY ${prefix}objcopy)
set(CMAKE_SIZE ${prefix}size)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
