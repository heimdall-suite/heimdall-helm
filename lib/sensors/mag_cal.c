#include "mag_cal.h"

#include <math.h>
#include <string.h>

#define MIN_HORIZONTAL_UT 2.0f
#define MIN_BOW_HORIZONTAL 0.1f /* cos of ~84 deg */
#define DEG_PER_RAD 57.29578f

/* The fit: an ellipsoid with its axes along the chip's,
     x^2 = p0 y^2 + p1 z^2 + p2 x + p3 y + p4 z + p5,
   least squares over every sample. Coordinates relative to the first
   sample, in double: fourth powers summed over thousands of samples. */
#define FIT_TERMS 6

static void regressors(MagCal const *cal, float const f[3], double phi[FIT_TERMS], double *target) {
    double const x = (double)f[0] - cal->origin[0];
    double const y = (double)f[1] - cal->origin[1];
    double const z = (double)f[2] - cal->origin[2];
    phi[0] = y * y;
    phi[1] = z * z;
    phi[2] = x;
    phi[3] = y;
    phi[4] = z;
    phi[5] = 1.0;
    *target = x * x;
}

void mag_cal_start(MagCal *cal) {
    memset(cal, 0, sizeof(*cal));
    for (int i = 0; i < 3; i++) {
        cal->min[i] = INFINITY;
        cal->max[i] = -INFINITY;
    }
}

static bool fit(MagCal const *cal, double centre[3], double axis[3]);

void mag_cal_add(MagCal *cal, float const field_ut[3]) {
    for (int i = 0; i < 3; i++) {
        if (!isfinite(field_ut[i])) {
            return;
        }
    }
    if (cal->haveFit) {
        double r2 = 0.0;
        for (int i = 0; i < 3; i++) {
            double const d = ((double)field_ut[i] - cal->origin[i] - cal->fitCentre[i]) / cal->fitAxis[i];
            r2 += d * d;
        }
        double const r = sqrt(r2);
        if (r < 1.0 - MAG_CAL_GATE || r > 1.0 + MAG_CAL_GATE) {
            cal->rejected++;
            return;
        }
    }
    if (cal->samples == 0U) {
        for (int i = 0; i < 3; i++) {
            cal->origin[i] = (double)field_ut[i];
        }
    }
    for (int i = 0; i < 3; i++) {
        cal->min[i] = field_ut[i] < cal->min[i] ? field_ut[i] : cal->min[i];
        cal->max[i] = field_ut[i] > cal->max[i] ? field_ut[i] : cal->max[i];
    }
    double phi[FIT_TERMS];
    double t;
    regressors(cal, field_ut, phi, &t);
    int k = 0;
    for (int r = 0; r < FIT_TERMS; r++) {
        for (int c = r; c < FIT_TERMS; c++) {
            cal->sumPP[k++] += phi[r] * phi[c];
        }
        cal->sumPT[r] += phi[r] * t;
    }
    cal->samples++;
    if (cal->samples >= MAG_CAL_MIN_SAMPLES && cal->samples % MAG_CAL_REFIT_EVERY == 0U) {
        cal->haveFit = fit(cal, cal->fitCentre, cal->fitAxis);
    }
}


/* Solves the normal equations in place (Gaussian elimination, partial
   pivoting). False if they're singular: the samples don't pin the
   ellipsoid down. */
static bool solve(double a[FIT_TERMS][FIT_TERMS], double b[FIT_TERMS], double out[FIT_TERMS]) {
    for (int col = 0; col < FIT_TERMS; col++) {
        int pivot = col;
        for (int r = col + 1; r < FIT_TERMS; r++) {
            if (fabs(a[r][col]) > fabs(a[pivot][col])) {
                pivot = r;
            }
        }
        if (fabs(a[pivot][col]) < 1e-12) {
            return false;
        }
        if (pivot != col) {
            for (int c = 0; c < FIT_TERMS; c++) {
                double const tmp = a[col][c];
                a[col][c] = a[pivot][c];
                a[pivot][c] = tmp;
            }
            double const tmp = b[col];
            b[col] = b[pivot];
            b[pivot] = tmp;
        }
        for (int r = col + 1; r < FIT_TERMS; r++) {
            double const f = a[r][col] / a[col][col];
            for (int c = col; c < FIT_TERMS; c++) {
                a[r][c] -= f * a[col][c];
            }
            b[r] -= f * b[col];
        }
    }
    for (int r = FIT_TERMS - 1; r >= 0; r--) {
        double s = b[r];
        for (int c = r + 1; c < FIT_TERMS; c++) {
            s -= a[r][c] * out[c];
        }
        out[r] = s / a[r][r];
    }
    return true;
}

/* sumPP's index of term pair (r, c), r <= c: rows packed upper-triangular. */
static int pp(int r, int c) {
    return r * FIT_TERMS - r * (r - 1) / 2 + (c - r);
}

/* The ellipsoid's centre (relative to origin) and its three semi-axes.
   False if the samples don't make one. */
static bool fit(MagCal const *cal, double centre[3], double axis[3]) {
    if (cal->samples < 10U) {
        return false;
    }
    /* Static: 350 bytes, too many for a sensor task's stack. So not
       reentrant (mag_cal.h). */
    static double a[FIT_TERMS][FIT_TERMS];
    static double b[FIT_TERMS];
    static double p[FIT_TERMS];
    int k = 0;
    for (int r = 0; r < FIT_TERMS; r++) {
        for (int c = r; c < FIT_TERMS; c++) {
            a[r][c] = a[c][r] = cal->sumPP[k++];
        }
        b[r] = cal->sumPT[r];
    }
    if (!solve(a, b, p)) {
        return false;
    }

    /* x^2 + B y^2 + C z^2 + D x + E y + F z + G = 0 */
    double const B = -p[0];
    double const C = -p[1];
    if (!(B > 0.0) || !(C > 0.0)) {
        return false; /* not an ellipsoid */
    }
    centre[0] = p[2] / 2.0;
    centre[1] = p[3] / (2.0 * B);
    centre[2] = p[4] / (2.0 * C);
    double const K = centre[0] * centre[0] + B * centre[1] * centre[1] + C * centre[2] * centre[2] + p[5];
    if (!(K > 0.0)) {
        return false;
    }
    axis[0] = sqrt(K);
    axis[1] = sqrt(K / B);
    axis[2] = sqrt(K / C);
    return true;
}

/* How far the samples spread from the centre along one axis, RMS, as a
   share of that axis: 0.577 for a sphere covered evenly, about 0 on the
   axis a flat turn never moves. From the sums the fit keeps: y^2 and z^2
   (by 1), x^2 (the target), and x, y, z. */
static double spread(MagCal const *cal, double const centre[3], double const axis[3], int i) {
    double const n = cal->sumPP[pp(5, 5)];
    double const sum = cal->sumPP[pp(2 + i, 5)];
    double const sumSq = i == 0 ? cal->sumPT[5] : cal->sumPP[pp(i - 1, 5)];
    double const meanSq = (sumSq - 2.0 * centre[i] * sum) / n + centre[i] * centre[i];
    return meanSq > 0.0 ? sqrt(meanSq) / axis[i] : 0.0;
}

#define SPHERE_SPREAD 0.577

uint8_t mag_cal_coverage_pct(MagCal const *cal) {
    double centre[3];
    double axis[3];
    if (!fit(cal, centre, axis)) {
        return 0U;
    }
    double least = 1.0;
    for (int i = 0; i < 3; i++) {
        double const s = spread(cal, centre, axis, i);
        least = s < least ? s : least;
    }
    double const pct = 100.0 * least / SPHERE_SPREAD;
    return (uint8_t)(pct > 100.0 ? 100.0 : pct);
}

MagCalResult mag_cal_finish(MagCal const *cal, float offset_ut[3], float scale[3]) {
    if (cal->samples < MAG_CAL_MIN_SAMPLES) {
        return MAG_CAL_TOO_FEW;
    }
    double centre[3];
    double axis[3];
    if (!fit(cal, centre, axis) || mag_cal_coverage_pct(cal) < MAG_CAL_MIN_COVERAGE_PCT) {
        return MAG_CAL_NOT_TURNED;
    }
    double const radius = (axis[0] + axis[1] + axis[2]) / 3.0;
    if (radius < (double)MAG_CAL_MIN_RADIUS_UT || radius > (double)MAG_CAL_MAX_RADIUS_UT) {
        return MAG_CAL_FIELD_RANGE;
    }
    for (int i = 0; i < 3; i++) {
        offset_ut[i] = (float)(centre[i] + cal->origin[i]);
        scale[i] = (float)(radius / axis[i]);
    }
    return MAG_CAL_OK;
}

static float dot(float const a[3], float const b[3]) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

bool mag_heading_deg(float const field_boat[3], float const up[3], float *heading_deg) {
    float const down[3] = {-up[0], -up[1], -up[2]};

    /* The bow, flattened onto the horizontal. */
    float bow[3] = {1.0f - down[0] * down[0], -down[0] * down[1], -down[0] * down[2]};
    float const bowLength = sqrtf(dot(bow, bow));
    if (bowLength < MIN_BOW_HORIZONTAL) {
        return false;
    }
    for (int i = 0; i < 3; i++) {
        bow[i] /= bowLength;
    }
    /* Starboard, horizontal: down x bow. */
    float const starboard[3] = {down[1] * bow[2] - down[2] * bow[1], down[2] * bow[0] - down[0] * bow[2],
                                down[0] * bow[1] - down[1] * bow[0]};

    float const ahead = dot(field_boat, bow);
    float const right = dot(field_boat, starboard);
    if (ahead * ahead + right * right < MIN_HORIZONTAL_UT * MIN_HORIZONTAL_UT) {
        return false;
    }
    /* North to the right of the bow means the bow points west of it. */
    float h = DEG_PER_RAD * atan2f(-right, ahead);
    if (h < 0.0f) {
        h += 360.0f;
    }
    if (h >= 360.0f) {
        h -= 360.0f;
    }
    *heading_deg = h;
    return true;
}
