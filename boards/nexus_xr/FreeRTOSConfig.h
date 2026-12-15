#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

/* configCPU_CLOCK_HZ must match system_clock_config() in board.c. */
#define configUSE_PREEMPTION 1
#define configCPU_CLOCK_HZ (216000000UL) /* from HSE or HSI, the same either way */
#define configTICK_RATE_HZ 1000
#define configMAX_PRIORITIES 7
#define configMINIMAL_STACK_SIZE 128
/* Every task and queue is made at boot. With GPS and the compass running
   (2026-12-16) `diag heap` showed 44 KB of 64 KB free, min_ever the same;
   48 KB leaves 28 KB spare and keeps RAM under CI's 50 % ceiling. */
#define configTOTAL_HEAP_SIZE (48 * 1024)
#define configMAX_TASK_NAME_LEN 16
#define configUSE_16_BIT_TICKS 0
#define configUSE_MUTEXES 1
#define configUSE_RECURSIVE_MUTEXES 1
#define configUSE_COUNTING_SEMAPHORES 1
#define configUSE_TIMERS 1
#define configTIMER_TASK_PRIORITY 4
#define configTIMER_QUEUE_LENGTH 10
#define configTIMER_TASK_STACK_DEPTH 256
#define configUSE_IDLE_HOOK 1 /* main.c: WFI while idle */
#define configUSE_TICK_HOOK 0
#define configCHECK_FOR_STACK_OVERFLOW 2
#define configUSE_MALLOC_FAILED_HOOK 1

/* FreeRTOS's own checks (#104): NULL handles, an API called from an
   interrupt above configMAX_SYSCALL_INTERRUPT_PRIORITY, a wrong NVIC
   priority grouping, and more. A failed one halts in main.c's
   vAssertCalled(), like the other hooks, so the watchdog resets the
   board. */
#ifndef __ASSEMBLER__
void vAssertCalled(void);
#endif
#define configASSERT(x)          do {                             if ((x) == 0) {                  vAssertCalled();         }                        } while (0)
#define configQUEUE_REGISTRY_SIZE 8

/* `diag tasks`: how much CPU each task takes, counted in CPU cycles
   (lib/debug/runtime_stats.c). Costs a few bytes per task. */
#define configUSE_TRACE_FACILITY 1
#define configGENERATE_RUN_TIME_STATS 1
#ifndef __ASSEMBLER__
#include <stdint.h>
void runtime_stats_counter_start(void);
uint32_t runtime_stats_counter(void);
#endif
#define portCONFIGURE_TIMER_FOR_RUN_TIME_STATS() runtime_stats_counter_start()
#define portGET_RUN_TIME_COUNTER_VALUE() runtime_stats_counter()

#define configPRIO_BITS 4
#define configLIBRARY_LOWEST_INTERRUPT_PRIORITY 0xf
#define configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY 5
#define configKERNEL_INTERRUPT_PRIORITY \
    (configLIBRARY_LOWEST_INTERRUPT_PRIORITY << (8 - configPRIO_BITS))
#define configMAX_SYSCALL_INTERRUPT_PRIORITY \
    (configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY << (8 - configPRIO_BITS))

#define INCLUDE_vTaskPrioritySet 1
#define INCLUDE_uxTaskPriorityGet 1
#define INCLUDE_vTaskDelete 1
#define INCLUDE_vTaskSuspend 1
#define INCLUDE_vTaskDelayUntil 1
#define INCLUDE_vTaskDelay 1
#define INCLUDE_xTaskGetSchedulerState 1
#define INCLUDE_xTaskGetCurrentTaskHandle 1
#define INCLUDE_uxTaskGetStackHighWaterMark 1
#define INCLUDE_xTaskGetHandle 1 /* `diag wedge <task>` (#80) */

/* Cortex-M7 port handlers: renaming FreeRTOS's own function names to the
   CMSIS vector table's weak symbol names, so port.c's definitions satisfy
   the vector table directly. SysTick_Handler is NOT renamed here — this
   project provides its own (src/main.c), which calls HAL_IncTick() and
   xPortSysTickHandler() in sequence; see that file for why. */
#define vPortSVCHandler SVC_Handler
#define xPortPendSVHandler PendSV_Handler

#endif /* FREERTOS_CONFIG_H */
