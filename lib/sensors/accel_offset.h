#ifndef HELM_ACCEL_OFFSET_H
#define HELM_ACCEL_OFFSET_H

#include <stdint.h>

/* Accelerometer offset from two still readings, the board turned about
   180 degrees on the same spot between them (#173). A real tilt of the
   surface turns with the board and changes sign in the chip's X and Y; an
   offset doesn't. So half the sum of the two readings is what's left of
   the offset, and half the difference the surface's tilt.

   Pure arithmetic, no RTOS: imu.c measures, this decides (PC-tested). */

typedef enum {
    ACCEL_OFFSET_OK,
    ACCEL_OFFSET_NOT_FLAT,    /* a reading more than 30 deg from flat */
    ACCEL_OFFSET_NOT_TURNED,  /* the turn between them wasn't 150-210 deg */
    ACCEL_OFFSET_TOO_LARGE,   /* beyond ACCEL_OFFSET_MAX_MG: not a chip's offset */
} AccelOffsetResult;

#define ACCEL_OFFSET_MAX_MG 300

/* first and second: mean accel, g, chip axes, with the offset in use
   already removed. turnedDeg: the gyro's turn about chip Z between them.
   inUseMg: the offset in use, mg, X and Y. On OK, outMg is the new offset
   (in use plus what's left), rounded to whole mg. */
AccelOffsetResult accel_offset_compute(float const first[3], float const second[3], float turnedDeg,
                                       int32_t const inUseMg[2], int32_t outMg[2]);

char const *accel_offset_result_name(AccelOffsetResult result);

#endif /* HELM_ACCEL_OFFSET_H */
