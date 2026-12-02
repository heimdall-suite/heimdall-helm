#ifndef HELM_SENSORS_H
#define HELM_SENSORS_H

/* Status every sensor driver reports
   (.docs/architecture/sensors.md). Deliberately not telemetry.h's type:
   sensors feed control, telemetry feeds the radio. Whether a consumer
   needs a sensor or can do without is the consumer's decision. */
typedef enum {
    SENSOR_STATUS_OK,
    SENSOR_STATUS_STALE,
    SENSOR_STATUS_FAILED,
} SensorStatus;

#endif /* HELM_SENSORS_H */
