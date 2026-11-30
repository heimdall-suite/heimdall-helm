#ifndef HELM_TASK_PRIORITIES_H
#define HELM_TASK_PRIORITIES_H

/* Every task's priority (#77), most important first. A HIGHER number is
   MORE important: the opposite of "prio #1", and of the chip's interrupt
   priorities, where 0 is the most urgent. Use the names, never a number.

   Next to supervisor.h because that folder is on every module's include
   path, the explicitly built ones included (scripts/add_sensors.py). */

/* 6: `diag wedge` only, to starve the supervisor. */

/* Must run when anything below it is stuck. */
#define TASK_PRIO_SUPERVISOR 5

/* RX, Mapping, Control, Output, Servo: done before the servo frame edge
   (lib/servo, #78). One level for all of them: they run in sequence, and
   at equal priority one stuck in a loop can't starve the others, so the
   supervisor's fallback still gets through to the servos. */
#define TASK_PRIO_FLIGHT 4 /* same as FreeRTOS's timer task: no software timers are used */

/* S.Port: must answer within ~6.5ms of a poll. */
#define TASK_PRIO_LINK 3

/* IMU, baro, battery, GPS, telemetry gather: 20ms and slower. The IMU
   stays here until its bus reads have a timeout and afroflight32's shared
   I2C bus has a lock (#49). */
#define TASK_PRIO_SENSORS 2

/* CLI, heartbeat. */
#define TASK_PRIO_BACKGROUND 1

#endif /* HELM_TASK_PRIORITIES_H */
