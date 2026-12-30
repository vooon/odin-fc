/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

/* The C906's timer block has no mtime register and takes 32-bit accesses
   only, so the kernel's own tick code does not fit: ours is in tick.cpp. */
#define configMTIME_BASE_ADDRESS 0
#define configMTIMECMP_BASE_ADDRESS 0
#define configCPU_CLOCK_HZ 0            /* used by the kernel's tick code only */
/* configENABLE_FPU comes from CMakeLists.txt: the port's assembly needs it and
   does not read this file. */
#if configENABLE_FPU != 1
#error configENABLE_FPU must be 1
#endif

#define configTICK_RATE_HZ 1000
#define configTICK_TYPE_WIDTH_IN_BITS TICK_TYPE_WIDTH_64_BITS
#define configUSE_PREEMPTION 1
#define configUSE_TIME_SLICING 1
#define configMAX_PRIORITIES 8
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 0
#define configMINIMAL_STACK_SIZE 512    /* words of 8 bytes */
#define configMAX_TASK_NAME_LEN 16
#define configUSE_IDLE_HOOK 0
#define configUSE_TICK_HOOK 0

/* No heap: every task and queue has its memory reserved when the firmware is
   linked. */
#define configSUPPORT_STATIC_ALLOCATION 1
#define configSUPPORT_DYNAMIC_ALLOCATION 0
#define configKERNEL_PROVIDED_STATIC_MEMORY 1

#define configUSE_TIMERS 0
#define configUSE_MUTEXES 1
#define configUSE_TASK_NOTIFICATIONS 1
#define configCHECK_FOR_STACK_OVERFLOW 2

#define INCLUDE_vTaskDelay 1
#define INCLUDE_xTaskDelayUntil 1
#define INCLUDE_vTaskSuspend 1
#define INCLUDE_vTaskPrioritySet 0
#define INCLUDE_vTaskDelete 0
#define INCLUDE_xTaskGetSchedulerState 1
#define INCLUDE_xTaskGetCurrentTaskHandle 1

#ifndef __ASSEMBLER__
#ifdef __cplusplus
extern "C"
#endif
void odin_assert_failed(const char *file, int line);
#define configASSERT(x) do { if (!(x)) odin_assert_failed(__FILE__, __LINE__); } while (0)
#endif
