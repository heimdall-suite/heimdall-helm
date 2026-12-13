#include "FreeRTOS.h"
#include "task.h"
#include "board.h"
#include "board_features.h"
#include "control.h"
#include "heartbeat.h"
#include "mapping.h"
#include "output.h"
#include "rx.h"
#include "servo.h"
#include "supervisor.h"
#include "telemetry.h"

#include "board_hal.h"

#if HELM_HAS_ROM_BOOTLOADER_JUMP
#include "bootloader.h"
#endif
#if HELM_FEATURE_CLI
#include "cli.h"
#endif
#if HELM_FEATURE_PARAMS_PERSIST
#include "params.h"
#endif
#if HELM_FEATURE_RADIO_CFG
#include "radio_cfg.h"
#endif
#if HELM_FEATURE_TELEMETRY_SPORT && HELM_HAS_SPORT_UART
#include "sport.h"
#endif
#if HELM_FEATURE_TELEMETRY_CRSF && HELM_HAS_CRSF_TX
#include "crsf_telemetry.h"
#endif
#if HELM_HAS_IMU
#include "imu.h"
#endif
#if HELM_FEATURE_ATTITUDE
#include "attitude_task.h"
#endif
#if HELM_HAS_BARO
#include "baro.h"
#endif
#if HELM_HAS_BATTERY_SENSE
#include "battery.h"
#endif
#if HELM_HAS_GPS_UART_TRANSPORT
#include "gps.h"
#endif
#if HELM_HAS_EXT_I2C
#include "mag.h"
#endif
#if HELM_HAS_SPI_NAND
#include "log_storage.h"
#endif
#if HELM_FEATURE_BLACKBOX && HELM_HAS_SPI_NAND
#include "blackbox.h"
#endif

extern void xPortSysTickHandler(void);

/* Unrecoverable init failure, from board.c and HAL setup. Halts: once the
   supervisor has started the watchdog, that resets the board. */
void Error_Handler(void) {
    __disable_irq();
    for (;;) {
    }
}

/* FreeRTOS hook: the heap is exhausted. */
void vApplicationMallocFailedHook(void) {
    __disable_irq();
    for (;;) {
    }
}

/* configASSERT failed (FreeRTOSConfig.h, #104): FreeRTOS was misused. */
void vAssertCalled(void) {
    __disable_irq();
    for (;;) {
    }
}

/* FreeRTOS hook: a task overflowed its stack (configCHECK_FOR_STACK_OVERFLOW). */
void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName) {
    (void)xTask;
    (void)pcTaskName;
    __disable_irq();
    for (;;) {
    }
}

/* FreeRTOS hook: nothing is ready to run. Sleep until the next interrupt
   (the 1 ms tick at the latest) instead of spinning at full clock: the
   cores run their peripherals and wake on any interrupt, so timing only
   changes by the few cycles a wake takes. Less heat, mostly. The barrier
   first lets outstanding memory writes finish, as ARM recommends before
   WFI. */
void vApplicationIdleHook(void) {
    __DSB();
    __WFI();
}

/* Feeds HAL's millisecond tick (HAL_Delay() during board_init()) and,
   once the scheduler runs, FreeRTOS's. */
void SysTick_Handler(void) {
    HAL_IncTick();
    if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) {
        xPortSysTickHandler();
    }
}

/* The startup file's vector table, linked at the start of flash. */
extern uint32_t const g_pfnVectors[];

/* Composition root for every board. Board-specific init lives in
   boards/<target>/board.c; which modules start is decided by
   board_features.h. Every module creates and seeds its queue in its
   _start(), before the scheduler runs, so the start order only matters
   for params_init(), whose values rx/output/servo read while starting. */
int main(void) {
#if HELM_HAS_ROM_BOOTLOADER_JUMP
    // Must come before HAL_Init()/board_init() touch any clock or
    // peripheral: the ROM bootloader expects reset state.
    bootloader_jump_if_requested();
#endif

    // Our own vector table (#104). A ROM bootloader's "leave"/"Go" starts
    // this firmware with a jump, not a reset, so VTOR still points at the
    // ROM's table: on F7 that's 0x1FF00000 after DFU, which FreeRTOS's
    // handler check caught in xPortStartScheduler.
    SCB->VTOR = (uint32_t)g_pfnVectors;
    __DSB();

    HAL_Init();

#if HELM_HAS_IWDG
    // The watchdog from here on (#144), so a hang during start-up resets
    // the board too: board_init(), a module's _start(), or the scheduler
    // start itself. The supervisor task feeds it once running: on the
    // bench the first feed came 10 ms after this, of a ~250 ms timeout.
    // After the bootloader jump: a running IWDG would reset the ROM
    // bootloader.
    board_iwdg_init();
#endif

    board_init();

    // Before any module registers with it. On boards with HELM_HAS_IWDG
    // its task feeds the watchdog started above.
    supervisor_start();

#if HELM_FEATURE_PARAMS_PERSIST
    params_init();
#endif

    // Receiver -> Mapping -> Control -> Output -> Servo
    rx_start();
    mapping_start();
    control_start();
    output_start();
    servo_start();

#if HELM_HAS_IMU
    imu_start();
#endif

#if HELM_HAS_IMU && HELM_FEATURE_ATTITUDE
    // Pitch and roll from every IMU sample (#49).
    attitude_start();
#endif

#if HELM_HAS_BARO
    baro_start();
#endif

#if HELM_HAS_BATTERY_SENSE
    battery_start();
#endif

#if HELM_HAS_GPS_UART_TRANSPORT
    // Which port, if any, is gps.port/gps.source's runtime pick.
    gps_start();
#endif

#if HELM_HAS_EXT_I2C
    // An external compass (#57): mag.port/mag.source pick it at run time.
    mag_start();
#endif

#if HELM_HAS_SPI_NAND
    // Log storage (#127); the chip is mounted on first use.
    log_storage_start();
#endif
#if HELM_FEATURE_BLACKBOX && HELM_HAS_SPI_NAND
    // Raw IMU and state, on log.record.ch or `log start` (#43).
    blackbox_start();
#endif

#if HELM_FEATURE_CLI
    cli_start();
#endif

#if HELM_FEATURE_TELEMETRY
    telemetry_start();
#endif

#if HELM_FEATURE_RADIO_CFG
    // Settings from the radio (#76): the links below queue its requests.
    radio_cfg_start(HELM_BOARD_NAME, HELM_FW_REV);
#endif

#if HELM_FEATURE_TELEMETRY_SPORT && HELM_HAS_SPORT_UART
    sport_start();
#endif

#if HELM_FEATURE_TELEMETRY && HELM_FEATURE_TELEMETRY_CRSF && HELM_HAS_CRSF_TX
    // To the receiver CRSF binds, if any (#19); reads the telemetry table.
    crsf_telemetry_start();
#endif

    debug_heartbeat_start();
    vTaskStartScheduler();

    for (;;) {
    }
}
