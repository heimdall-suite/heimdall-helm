#include "control.h"

#include <string.h>
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "task_priorities.h"
#include "supervisor.h"
#include "pipeline.h"
#include "mapping.h"

/* Woken by the frame clock just before each servo frame (servo.c, #78). */

static QueueHandle_t control_queue;

#if HELM_FEATURE_TEST_FUNCTION
/* Bench-only (#79). Adds an offset, so a pulse shows it came through a
   function, and delays it by a known number of control cycles, to check
   the latency measurement itself (#78). A history buffer rather than a
   blocking wait: blocking here would delay Pitch too. 164 raw ticks =
   100us at the default 1000/1500/2000 trim (820 ticks per 500us). */
#define TEST_FUNCTION_OFFSET_RAW 164U
#define TEST_FUNCTION_DELAY_CYCLES 5U

static void test_function_step(bool rxOk, uint16_t input, ControlFrame *out) {
    static uint16_t history[TEST_FUNCTION_DELAY_CYCLES];
    static uint8_t next;
    static uint8_t filled;

    out->testActive = false;
    out->testOutput = 0U;

    if (!rxOk) {
        /* Never replay pre-failsafe values once the signal returns. */
        next = 0U;
        filled = 0U;
        return;
    }

    if (filled == TEST_FUNCTION_DELAY_CYCLES) {
        out->testActive = true;
        out->testOutput = (uint16_t)(history[next] + TEST_FUNCTION_OFFSET_RAW);
    } else {
        filled++;
    }
    history[next] = input;
    next = (uint8_t)((next + 1U) % TEST_FUNCTION_DELAY_CYCLES);
}
#endif

static void control_task(void *arg) {
    (void)arg;

    ControlFrame fallback = {0};
    fallback.status = RX_STATUS_FAILSAFE;
    SupervisorHandle handle = supervisor_register("control", control_queue, &fallback,
                                                   sizeof(fallback),
                                                   pdMS_TO_TICKS(PIPELINE_SUPERVISOR_LIMIT_MS));

    for (;;) {
        pipeline_wait(PIPELINE_WAKE_TIMEOUT_MS);

        MappingFrame in;
        mapping_get_latest(&in);

        ControlFrame out;
        memcpy(out.channels, in.channels, sizeof(out.channels));
        out.status = in.status;

        /* No control law yet (#35, #38): the target passes through in every mode,
           on to the output's trim. pitchActive follows whether Pitch's input is
           valid, not the mode; when it isn't, the output's failsafe applies
           (`out<N>.fs`, #66). */
        out.pitchActive = in.pitchValid;
        out.pitchOutput = in.pitchTarget;

#if HELM_FEATURE_TEST_FUNCTION
        test_function_step(in.pitchValid, in.pitchTarget, &out);
#endif

        xQueueOverwrite(control_queue, &out);
        supervisor_kick(handle);
        pipeline_wake(PIPELINE_STAGE_OUTPUT);
    }
}

void control_start(void) {
    control_queue = xQueueCreate(1, sizeof(ControlFrame));

    ControlFrame initial = {0};
    initial.status = RX_STATUS_FAILSAFE;
    xQueueOverwrite(control_queue, &initial);

    TaskHandle_t task = NULL;
    xTaskCreate(control_task, "control", configMINIMAL_STACK_SIZE, NULL,
                TASK_PRIO_FLIGHT, &task);
    pipeline_register(PIPELINE_STAGE_CONTROL, task);
}

void control_get_latest(ControlFrame *out) {
    xQueuePeek(control_queue, out, 0);
}
