#ifndef HELM_MAG_CAL_H
#define HELM_MAG_CAL_H

#include <stdbool.h>
#include <stdint.h>

/* Compass calibration and heading (#177). Plain math: no FreeRTOS, HAL
   or params, so tests/test_mag_cal.c runs it on a PC.

   Calibration: the field the chip measures, turned through every
   direction, draws a sphere of the Earth's field, moved by an offset
   (hard iron: magnetised parts near the chip) and stretched along any
   three directions (soft iron: iron near the chip bending the field).
   A least-squares fit of that ellipsoid over every sample gives both:
   its centre is the offset, and the symmetric matrix that turns it back
   into a sphere is the soft-iron correction. Not from each axis's
   extremes: one moment near a magnet or a steel desk moves those by
   13 uT (#177); in a fit it is one sample of thousands. Done in the
   chip's axes; mounted, the boat's own iron is in it too. */

/* Counted samples (MAG_CAL_MIN_STEP_UT apart): turning a full circle in
   10 s counts about 20 a second. */
#define MAG_CAL_MIN_SAMPLES 250U

/* The Earth's field is 25-65 uT; outside this, it isn't the Earth's
   field that was measured (a magnet, a motor). */
#define MAG_CAL_MIN_RADIUS_UT 15.0f
#define MAG_CAL_MAX_RADIUS_UT 100.0f

/* Coverage: the corrected sphere in MAG_CAL_CELLS sectors (a cube's six
   faces, each in four), a sector counting once MAG_CAL_CELL_MIN samples
   are in it. At least MAG_CAL_MIN_COVERAGE_PCT of them: the module was
   turned through nearly every direction, each face up and down. */
#define MAG_CAL_CELLS 24U
#define MAG_CAL_CELL_MIN 3U
#define MAG_CAL_MIN_COVERAGE_PCT 75U

/* How round the corrected samples are: the RMS of their radius against
   its mean, at most this. Noise is well under 1 %; a few % is a field
   that bends as the module moves (a desk, a cable, a magnet nearby). */
#define MAG_CAL_MAX_RESIDUAL_PCT 5.0f

/* The soft-iron matrix stays within this of identity, per element: as
   the params can hold it (mag.scale.*, mag.soft.*). */
#define MAG_CAL_MIN_SCALE 0.5f
#define MAG_CAL_MAX_SCALE 2.0f
#define MAG_CAL_MAX_CROSS 0.5f

/* Once MAG_CAL_MIN_SAMPLES are in, the fit is redone every this many.
   With half the sectors covered, a sample further than MAG_CAL_GATE of
   the radius from it is left out: a moment near a magnet or the desk.
   Not before: a fit of one side only can be far off. */
#define MAG_CAL_REFIT_EVERY 50U
#define MAG_CAL_GATE 0.25
#define MAG_CAL_GATE_COVERAGE_PCT 50U

/* A sample counts only once the field has moved this far from the last
   one that did. Lying still adds nothing, wherever it lies (the bench:
   put down next to a tool, 1500 samples of one spot pulled the fit), and
   a slow part of the turn weighs no more than a fast one. Noise is about
   0.3 uT. */
#define MAG_CAL_MIN_STEP_UT 1.5f

#define MAG_CAL_TERMS 9

typedef struct {
    float min[3]; /* each axis's range, for `mag calibrate status` */
    float max[3];
    uint32_t samples;
    /* The fit's running sums (mag_cal.c), relative to the first sample. */
    double origin[3];
    double sumPP[MAG_CAL_TERMS * (MAG_CAL_TERMS + 1) / 2];
    double sumPT[MAG_CAL_TERMS];
    double sumTT;
    /* The latest fit, for the gate and the sectors: centre (relative to
       origin) and the matrix taking a sample to the unit sphere. */
    bool haveFit;
    double fitCentre[3];
    double fitUnit[3][3];
    uint32_t rejected; /* samples the gate left out */
    uint8_t cellCount[MAG_CAL_CELLS];
    bool haveLast;
    float last[3]; /* the last sample past MAG_CAL_MIN_STEP_UT */
} MagCal;

typedef enum {
    MAG_CAL_OK,
    MAG_CAL_TOO_FEW,     /* fewer than MAG_CAL_MIN_SAMPLES */
    MAG_CAL_NOT_TURNED,  /* coverage under MAG_CAL_MIN_COVERAGE_PCT, no ellipsoid fits, or one under MAG_CAL_MIN_RADIUS_UT */
    MAG_CAL_FIELD_RANGE, /* the radius is over MAG_CAL_MAX_RADIUS_UT: a magnet, not the Earth */
    MAG_CAL_POOR_FIT,    /* residual over MAG_CAL_MAX_RESIDUAL_PCT, or soft iron beyond the limits */
    MAG_CAL_BUSY,        /* mag.c: a param save or revert was running; nothing set */
} MagCalResult;

/* Not reentrant: the fit works in static memory, so one caller at a time
   across every MagCal (mag.c holds a mutex). */
void mag_cal_start(MagCal *cal);
void mag_cal_add(MagCal *cal, float const field_ut[3]);

/* How it's going, for `mag calibrate status` and the radio's wizard
   (#180). Without a fit yet, only coverage and cells. */
typedef struct {
    bool fitted;
    float radius_ut;    /* the corrected sphere's radius */
    float residual_pct; /* MAG_CAL_MAX_RESIDUAL_PCT */
    uint8_t coverage_pct;
    uint32_t cells; /* bit n: sector n has MAG_CAL_CELL_MIN samples (mag_cal.c's cell_of) */
} MagCalStatus;
void mag_cal_status(MagCal const *cal, MagCalStatus *out);

/* corrected = soft * (raw - offset): offset in uT, soft symmetric and
   near identity. Written only on OK. */
MagCalResult mag_cal_finish(MagCal const *cal, float offset_ut[3], float soft[3][3]);

/* The flat turn (#180): after the calibration, the module turned once
   around, level, at one spot. The heading needs only the field's
   horizontal part, so its circle's centre is what matters most, and a
   tumbling calibration near steel (a nailed floor, 2026-12-17) can miss
   it by a few uT: tens of degrees. A circle fitted to the corrected
   horizontal field over a flat turn gives that centre; the offset moves
   by it. In boat axes (forward, right, down), corrected. */
#define MAG_LEVEL_BINS 12U             /* 30 deg each: a full turn fills all */
#define MAG_LEVEL_MIN_SAMPLES 60U
#define MAG_LEVEL_MIN_STEP_UT 1.0f     /* as MAG_CAL_MIN_STEP_UT */
#define MAG_LEVEL_MIN_RADIUS_UT 5.0f   /* the Earth's horizontal field: 0 at the magnetic poles, 17 here */
#define MAG_LEVEL_MAX_RADIUS_UT 60.0f
#define MAG_LEVEL_MAX_SHIFT_UT 10.0f   /* more: the calibration or the spot is wrong, not off by a little */
#define MAG_LEVEL_MAX_RESIDUAL_PCT 5.0f
/* The vertical part, standard deviation: flat and at a clean spot, it
   barely moves as the module turns. More: tilted, or steel near that
   spot (on the nailed floor, about 1 uT). */
#define MAG_LEVEL_MAX_VERTICAL_SPREAD_UT 1.5f

typedef struct {
    uint32_t samples;
    /* Circle fit x^2 + y^2 = a x + b y + c: its sums. */
    double sx, sy, sxx, sxy, syy, st, stx, sty, stt;
    double sz, szz; /* the vertical part */
    uint16_t bins;  /* bit per MAG_LEVEL_BINS sector of the horizontal direction */
    bool haveLast;
    float last[3];
} MagLevel;

typedef struct {
    bool fitted;
    uint8_t turned_pct; /* sectors filled */
    uint16_t bins;      /* which: bit n, the field 30n-30n+30 deg from ahead towards the right */
    float centre_ut[2]; /* forward, right */
    float radius_ut;
    float residual_pct;
    float vertical_spread_ut;
} MagLevelStatus;

void mag_level_start(MagLevel *level);
void mag_level_add(MagLevel *level, float const boat_ut[3]);
void mag_level_status(MagLevel const *level, MagLevelStatus *out);

/* The centre (forward, right, uT) to take off the corrected field.
   Written only on OK: TOO_FEW, NOT_TURNED (not every sector), FIELD_RANGE
   (the radius), POOR_FIT (not a circle, not level or not a clean spot,
   or a shift over MAG_LEVEL_MAX_SHIFT_UT). */
MagCalResult mag_level_finish(MagLevel const *level, float centre_ut[2]);

/* m x = b, 3x3. False if singular. */
bool mag_cal_solve3(float const m[3][3], float const b[3], float x[3]);

/* Heading from a corrected field in the boat's axes (forward, right,
   down), the compass level: 0-360, clockwise from magnetic north seen
   from above. The module alone, no attitude (#177): right while level,
   heel and pitch swing it as any magnetic compass. False when the
   field's horizontal part is too weak to give one (under 2 uT). */
bool mag_heading_deg(float const field_boat[3], float *heading_deg);

#endif /* HELM_MAG_CAL_H */
