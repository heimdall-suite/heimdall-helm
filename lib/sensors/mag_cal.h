#ifndef HELM_MAG_CAL_H
#define HELM_MAG_CAL_H

#include <stdbool.h>
#include <stdint.h>

/* Compass calibration and heading (#177). Plain math: no FreeRTOS, HAL
   or params, so tests/test_mag_cal.c runs it on a PC.

   Calibration: the field the chip measures, turned through every
   direction, draws a sphere of the Earth's field around an offset (hard
   iron: magnetised parts near the chip), stretched a little per axis
   (soft iron). A least-squares fit of that ellipsoid, its axes along
   the chip's, over every sample, gives the offset (its centre) and the
   scales (its axes against their mean). Not from each axis's extremes:
   one moment near a magnet or a steel desk moved those by 13 uT on the
   bench (#177); in a fit it is one sample of thousands. Done in the chip's
   axes, so a calibration of the module on the bench holds once it is
   mounted; the boat's own iron is a later step if it turns out to
   matter. */

/* At 50 Hz: 5 s of turning, at least. */
#define MAG_CAL_MIN_SAMPLES 250U

/* The Earth's field is 25-65 uT; outside this, it isn't the Earth's
   field that was measured (a magnet, a motor). */
#define MAG_CAL_MIN_RADIUS_UT 15.0f
#define MAG_CAL_MAX_RADIUS_UT 100.0f

/* mag_cal_coverage_pct() at least this: the module was turned through
   every direction, not only around one axis. */
#define MAG_CAL_MIN_COVERAGE_PCT 50U

/* Once MAG_CAL_MIN_SAMPLES are in, the fit is redone every this many,
   and a sample further than MAG_CAL_GATE of the radius from it is left
   out: a moment near a magnet or the desk. */
#define MAG_CAL_REFIT_EVERY 50U
#define MAG_CAL_GATE 0.25

typedef struct {
    float min[3]; /* each axis's range, for `mag calibrate status` */
    float max[3];
    uint32_t samples;
    /* The fit's running sums (mag_cal.c), relative to the first sample. */
    double origin[3];
    double sumPP[21];
    double sumPT[6];
    /* The latest fit, for the gate. */
    bool haveFit;
    double fitCentre[3];
    double fitAxis[3];
    uint32_t rejected; /* samples the gate left out */
} MagCal;

typedef enum {
    MAG_CAL_OK,
    MAG_CAL_TOO_FEW,     /* fewer than MAG_CAL_MIN_SAMPLES */
    MAG_CAL_NOT_TURNED,  /* coverage under MAG_CAL_MIN_COVERAGE_PCT, or no ellipsoid fits */
    MAG_CAL_FIELD_RANGE, /* the radius isn't an Earth field */
    MAG_CAL_BUSY,        /* mag.c: a param save or revert was running; nothing set */
} MagCalResult;

/* Not reentrant: the fit works in static memory, so one caller at a time
   across every MagCal (mag.c holds a mutex). */
void mag_cal_start(MagCal *cal);
void mag_cal_add(MagCal *cal, float const field_ut[3]);

/* How evenly the samples so far go round the fitted ellipsoid, 0-100:
   along its least covered axis, their RMS spread from its centre against
   what a sphere covered evenly gives. 0 while no ellipsoid fits. A few
   samples near a magnet barely move it. */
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
