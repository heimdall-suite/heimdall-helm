#ifndef HELM_MAG_CAL_H
#define HELM_MAG_CAL_H

#include <stdbool.h>
#include <stdint.h>

/* Compass calibration and heading (#177). Plain math: no FreeRTOS, HAL
   or params, so tests/test_mag_cal.c runs it on a PC.

   Calibration: the field the chip measures, turned through every
   direction, draws a sphere of the Earth's field around an offset (hard
   iron: magnetised parts near the chip), stretched a little per axis
   (soft iron). The middle of each axis's range is the offset, and each
   axis's range against the mean gives its scale. Done in the chip's
   axes, so a calibration of the module on the bench holds once it is
   mounted; the boat's own iron is a later step if it turns out to
   matter. */

/* At 50 Hz: 5 s of turning, at least. */
#define MAG_CAL_MIN_SAMPLES 250U

/* The Earth's field is 25-65 uT; outside this, it isn't the Earth's
   field that was measured (a magnet, a motor). */
#define MAG_CAL_MIN_RADIUS_UT 15.0f
#define MAG_CAL_MAX_RADIUS_UT 100.0f

/* Every axis's range at least this share of the largest: the module
   was turned through every direction, not only around one axis. */
#define MAG_CAL_MIN_COVERAGE_PCT 80U

typedef struct {
    float min[3];
    float max[3];
    uint32_t samples;
} MagCal;

typedef enum {
    MAG_CAL_OK,
    MAG_CAL_TOO_FEW,     /* fewer than MAG_CAL_MIN_SAMPLES */
    MAG_CAL_NOT_TURNED,  /* an axis's range under MAG_CAL_MIN_COVERAGE_PCT of the largest */
    MAG_CAL_FIELD_RANGE, /* the radius isn't an Earth field */
    MAG_CAL_BUSY,        /* mag.c: a param save or revert was running; nothing set */
} MagCalResult;

void mag_cal_start(MagCal *cal);
void mag_cal_add(MagCal *cal, float const field_ut[3]);

/* The smallest axis range as a share of the largest, 0-100; 0 until the
   largest is a full Earth field across (2 x MAG_CAL_MIN_RADIUS_UT). */
uint8_t mag_cal_coverage_pct(MagCal const *cal);

/* offset (uT) and scale for corrected = (raw - offset) * scale. Written
   only on OK. */
MagCalResult mag_cal_finish(MagCal const *cal, float offset_ut[3], float scale[3]);

/* Heading from a corrected field in the boat's axes (forward, right,
   down, as ImuSample) and the attitude estimate's "up" (unit vector,
   boat axes; level is 0, 0, -1): the field and the bow projected onto
   the horizontal, and the angle between them, 0-360, clockwise from
   magnetic north seen from above. False when the field's horizontal
   part is too weak to give one (under 2 uT), or the bow points nearly
   straight up or down. */
bool mag_heading_deg(float const field_boat[3], float const up[3], float *heading_deg);

#endif /* HELM_MAG_CAL_H */
