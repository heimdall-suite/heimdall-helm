#ifndef HELM_MAG_H
#define HELM_MAG_H

#include <stdbool.h>
#include <stdint.h>
#include "sensors.h"
#include "mag_cal.h"

/* Magnetometer driver (#48, #57): an external compass on an I2C port,
   usually inside a GPS module. A plug-in part: it may be missing at boot
   or plugged in later, and the driver keeps looking for it once a
   second while it is missing.

   Built on boards with HELM_HAS_EXT_I2C. Which port, if any, is
   mag.port/mag.protocol/mag.source (#54), read once at start. An
   unassigned port and an unplugged module look the same: FAILED. */
#define MAG_PROTOCOL_IST8310 0U /* the only chip so far; another value never binds */

typedef struct {
    /* Microtesla, in the chip's axes (ist8310.h); only meaningful when
       status is OK or STALE; 0 while FAILED. */
    float field_ut[3];
    /* OK: a fresh measurement. STALE: the last one, after a missed read.
       FAILED: no chip, or it stopped answering. */
    SensorStatus status;
    /* mag.calibrated (#177). */
    bool calibrated;
    /* Magnetic heading, 0-360 clockwise from magnetic north (#177), from
       the module alone: right while it is level (mag_cal.h). Only while
       heading_valid: the field is OK or STALE, calibrated, and its
       horizontal part gives one. */
    bool heading_valid;
    float heading_deg;
} MagSample;

void mag_start(void);
void mag_get_latest(MagSample *out);

/* For `diag mag`. `addr` is the chip's I2C address while it is found,
   else 0. */
typedef struct {
    bool bound;        /* mag.source is direct, on a port and protocol this board can run */
    uint8_t addr;
    uint32_t reads_ok;
    uint32_t misses;   /* a read with no new measurement, or a bus error */
    uint32_t found;    /* times the chip was found: 1 normally, more after unplugging */
} MagCounters;
void mag_get_counters(MagCounters *out);

/* For `diag i2c`: the 7-bit addresses that answer on mag.port's I2C
   bus, and each one's register 0x00 (many chips' ID). Shares the bus
   with the mag task safely. Returns how many were written to `addrs`;
   false in `*portOk` if mag.port has no external I2C on this board. */
uint8_t mag_scan_bus(uint8_t addrs[], uint8_t reg0[], uint8_t max, bool *portOk);

/* Calibration (#177, mag_cal.h): start collecting, turn the module
   through every direction, finish. Collecting stops by itself after
   MAG_CALIBRATE_MAX_MS. On OK, finish sets mag.off.*, mag.scale.*,
   mag.soft.* and mag.calibrated (unsaved: param save keeps them) and
   they're in use at once; otherwise nothing changes. Either way
   collecting stops. */
#define MAG_CALIBRATE_MAX_MS 120000U

void mag_calibrate_start(void);
void mag_calibrate_cancel(void);
MagCalResult mag_calibrate_finish(float offset_ut[3], float soft[3][3]);

typedef struct {
    bool running;  /* started and not finished; false after the time limit too */
    bool started;  /* started and not finished */
    uint32_t samples;
    uint32_t rejected;   /* left out by the fit's gate (mag_cal.h) */
    MagCalStatus status; /* coverage, sectors, fit */
    float span_ut[3];    /* each chip axis's range so far */
} MagCalProgress;
void mag_calibrate_progress(MagCalProgress *out);

/* The flat turn (#180, mag_cal.h): once calibrated, the module turned
   once around, level, at one spot; finish moves mag.off.* (unsaved) by
   the horizontal centre left over, shift_ut in the chip's axes. Start
   refuses (false) while not calibrated. Starting it stops a calibration
   and the other way round; the same time limit. */
bool mag_level_turn_start(void);
void mag_level_turn_cancel(void);
MagCalResult mag_level_turn_finish(float shift_ut[3]);

typedef struct {
    bool running;
    bool started;
    uint32_t samples;
    MagLevelStatus status;
} MagLevelProgress;
void mag_level_turn_progress(MagLevelProgress *out);

#endif /* HELM_MAG_H */
