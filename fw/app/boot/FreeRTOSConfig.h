/* FreeRTOS configuration for the Mini Link Controller on NEORV32 (based on NEORV32's demo). */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#include <neorv32.h>

/* RISC-V port: machine timer from the NEORV32 CLINT */
#define configMTIME_BASE_ADDRESS                ( NEORV32_CLINT_BASE + 0xbff8u )
#define configMTIMECMP_BASE_ADDRESS             ( NEORV32_CLINT_BASE + 0x4000u )
#define configISR_STACK_SIZE_WORDS              ( 512 )

#define configCPU_CLOCK_HZ                      ( 100000000 )
#define configTICK_RATE_HZ                      ( (TickType_t)1000 )
#define configUSE_PREEMPTION                    ( 1 )
#define configUSE_PORT_OPTIMISED_TASK_SELECTION ( 1 )
#define configMAX_PRIORITIES                    ( 5 )
#define configMINIMAL_STACK_SIZE                ( (unsigned short)256 )
#define configMAX_TASK_NAME_LEN                 ( 12 )
#define configUSE_16_BIT_TICKS                  ( 0 )
#define configIDLE_SHOULD_YIELD                 ( 1 )

/* Memory: everything statically allocated (no heap) */
#define configSUPPORT_STATIC_ALLOCATION         ( 1 )
#define configSUPPORT_DYNAMIC_ALLOCATION        ( 0 )
#define configKERNEL_PROVIDED_STATIC_MEMORY     ( 1 )

#define configUSE_IDLE_HOOK                     ( 1 )   /* CPU-load measurement (main.c) */
#define configUSE_TICK_HOOK                     ( 0 )
#define configCHECK_FOR_STACK_OVERFLOW          ( 2 )
#define configUSE_MALLOC_FAILED_HOOK            ( 0 )
#define configUSE_MUTEXES                       ( 1 )
#define configUSE_COUNTING_SEMAPHORES           ( 1 )
#define configUSE_TASK_NOTIFICATIONS            ( 1 )
#define configUSE_STREAM_BUFFERS                ( 1 )
#define configUSE_TIMERS                        ( 0 )
#define configUSE_CO_ROUTINES                   ( 0 )
#define configUSE_TRACE_FACILITY                ( 1 )
#define configGENERATE_RUN_TIME_STATS           ( 0 )   /* enabled in Week 5 (mcycle-based CPU load) */
#define configQUEUE_REGISTRY_SIZE               ( 0 )

#define INCLUDE_vTaskDelay                      ( 1 )
#define INCLUDE_vTaskDelayUntil                 ( 1 )
#define INCLUDE_uxTaskGetStackHighWaterMark     ( 1 )
#define INCLUDE_xTaskGetSchedulerState          ( 1 )

void vAssertCalled(const char *file, int line);
#define configASSERT( x ) do { if ( ( x ) == 0 ) { vAssertCalled( __FILE__, __LINE__ ); } } while ( 0 )

#endif /* FREERTOS_CONFIG_H */
