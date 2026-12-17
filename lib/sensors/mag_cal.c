#include "mag_cal.h"

#include <math.h>
#include <string.h>

#define MIN_HORIZONTAL_UT 2.0f
#define DEG_PER_RAD 57.29578f

#define N MAG_CAL_TERMS

/* The fit: a general ellipsoid,
     x^2 = p0 y^2 + p1 z^2 + p2 xy + p3 xz + p4 yz + p5 x + p6 y + p7 z + p8,
   least squares over every sample (x^2's own factor 1: no ellipsoid has
   0 there). Coordinates relative to the first sample, in double: fourth
   powers summed over thousands of samples. The sums are all of it, a
   few hundred bytes however long the module is turned. */
static void terms(MagCal const *cal, float const f[3], double phi[N], double *target) {
    double const x = (double)f[0] - cal->origin[0];
    double const y = (double)f[1] - cal->origin[1];
    double const z = (double)f[2] - cal->origin[2];
    phi[0] = y * y;
    phi[1] = z * z;
    phi[2] = x * y;
    phi[3] = x * z;
    phi[4] = y * z;
    phi[5] = x;
    phi[6] = y;
    phi[7] = z;
    phi[8] = 1.0;
    *target = x * x;
}

/* sumPP's index of term pair (r, c), r <= c: rows packed upper-triangular. */
static int pp(int r, int c) {
    return r * N - r * (r - 1) / 2 + (c - r);
}

/* What fit() finds. centre relative to origin; a: (v - centre)' a (v -
   centre) = 1 on the ellipsoid; unit = sqrt(a), taking v - centre to
   the unit sphere; radius: the semi-axes' mean, the corrected
   sphere's. */
typedef struct {
    double centre[3];
    double a[3][3];
    double unit[3][3];
    double radius;
} Fit;

/* Static: a sensor task's stack has no room for the 9x9 system (CI's
   frame limit), so not reentrant (mag_cal.h). */
static struct {
    double m[N * N];
    double b[N];
    double p[N];
    double M[3][3];
    double m3[9];
    double rhs[3];
    double e[3][3];
    double v[3][3];
    double alpha[N + 1];
    Fit fit;
} s;

/* Solves a x = b in place (Gaussian elimination, partial pivoting), a
   n by n, row after row. False if singular: the samples don't pin the
   ellipsoid down. */
static bool solve(double *a, double *b, double *x, int n) {
    for (int col = 0; col < n; col++) {
        int pivot = col;
        for (int r = col + 1; r < n; r++) {
            if (fabs(a[r * n + col]) > fabs(a[pivot * n + col])) {
                pivot = r;
            }
        }
        if (fabs(a[pivot * n + col]) < 1e-12) {
            return false;
        }
        if (pivot != col) {
            for (int c = 0; c < n; c++) {
                double const tmp = a[col * n + c];
                a[col * n + c] = a[pivot * n + c];
                a[pivot * n + c] = tmp;
            }
            double const tmp = b[col];
            b[col] = b[pivot];
            b[pivot] = tmp;
        }
        for (int r = col + 1; r < n; r++) {
            double const f = a[r * n + col] / a[col * n + col];
            for (int c = col; c < n; c++) {
                a[r * n + c] -= f * a[col * n + c];
            }
            b[r] -= f * b[col];
        }
    }
    for (int r = n - 1; r >= 0; r--) {
        double sum = b[r];
        for (int c = r + 1; c < n; c++) {
            sum -= a[r * n + c] * x[c];
        }
        x[r] = sum / a[r * n + r];
    }
    return true;
}

/* Eigen-decomposition of a symmetric 3x3 (Jacobi rotations): a ends
   diagonal, its eigenvalues; v's columns the eigenvectors. */
static void eigen3(double a[3][3], double v[3][3]) {
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            v[r][c] = r == c ? 1.0 : 0.0;
        }
    }
    for (int sweep = 0; sweep < 50; sweep++) {
        double const off = a[0][1] * a[0][1] + a[0][2] * a[0][2] + a[1][2] * a[1][2];
        double const diag = a[0][0] * a[0][0] + a[1][1] * a[1][1] + a[2][2] * a[2][2];
        if (off <= 1e-28 * diag) {
            return;
        }
        for (int p = 0; p < 2; p++) {
            for (int q = p + 1; q < 3; q++) {
                if (a[p][q] == 0.0) {
                    continue;
                }
                double const theta = (a[q][q] - a[p][p]) / (2.0 * a[p][q]);
                double t = 1.0 / (fabs(theta) + sqrt(theta * theta + 1.0));
                if (theta < 0.0) {
                    t = -t;
                }
                double const c = 1.0 / sqrt(t * t + 1.0);
                double const sn = t * c;
                for (int k = 0; k < 3; k++) {
                    double const kp = a[k][p];
                    double const kq = a[k][q];
                    a[k][p] = c * kp - sn * kq;
                    a[k][q] = sn * kp + c * kq;
                }
                for (int k = 0; k < 3; k++) {
                    double const pk = a[p][k];
                    double const qk = a[q][k];
                    a[p][k] = c * pk - sn * qk;
                    a[q][k] = sn * pk + c * qk;
                }
                for (int k = 0; k < 3; k++) {
                    double const kp = v[k][p];
                    double const kq = v[k][q];
                    v[k][p] = c * kp - sn * kq;
                    v[k][q] = sn * kp + c * kq;
                }
            }
        }
    }
}

/* The ellipsoid through the samples so far, into s.fit. False if they
   don't make one. */
static bool fit(MagCal const *cal) {
    if (cal->samples < 20U) {
        return false;
    }
    int k = 0;
    for (int r = 0; r < N; r++) {
        for (int c = r; c < N; c++) {
            s.m[r * N + c] = s.m[c * N + r] = cal->sumPP[k++];
        }
        s.b[r] = cal->sumPT[r];
    }
    if (!solve(s.m, s.b, s.p, N)) {
        return false;
    }
    double const *p = s.p;

    /* v' M v + L v + G = 0, M = [1 -p2/2 -p3/2; . -p0 -p4/2; . . -p1],
       L = -(p5 p6 p7), G = -p8. Centre: M c = -L/2. */
    double (*const M)[3] = s.M;
    M[0][0] = 1.0;
    M[1][1] = -p[0];
    M[2][2] = -p[1];
    M[0][1] = M[1][0] = -p[2] / 2.0;
    M[0][2] = M[2][0] = -p[3] / 2.0;
    M[1][2] = M[2][1] = -p[4] / 2.0;
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            s.m3[r * 3 + c] = M[r][c];
        }
        s.rhs[r] = p[5 + r] / 2.0;
    }
    Fit *f = &s.fit;
    if (!solve(s.m3, s.rhs, f->centre, 3)) {
        return false;
    }
    /* (v - c)' M (v - c) = K, K = c' M c - G = c . (p5 p6 p7) / 2 + p8. */
    double const K = (f->centre[0] * p[5] + f->centre[1] * p[6] + f->centre[2] * p[7]) / 2.0 + p[8];
    if (!(K > 0.0)) {
        return false;
    }
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            f->a[r][c] = s.e[r][c] = M[r][c] / K;
        }
    }
    eigen3(s.e, s.v);
    double const l0 = s.e[0][0];
    double const l1 = s.e[1][1];
    double const l2 = s.e[2][2];
    if (!(l0 > 0.0) || !(l1 > 0.0) || !(l2 > 0.0)) {
        return false; /* not an ellipsoid */
    }
    double const r0 = sqrt(l0);
    double const r1 = sqrt(l1);
    double const r2 = sqrt(l2);
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            f->unit[r][c] = s.v[r][0] * r0 * s.v[c][0] + s.v[r][1] * r1 * s.v[c][1] + s.v[r][2] * r2 * s.v[c][2];
        }
    }
    f->radius = (1.0 / r0 + 1.0 / r1 + 1.0 / r2) / 3.0;
    return true;
}

/* The sector a direction on the unit sphere falls in: the cube face it
   points through (axis and sign), then that face's quarter (the other
   two axes' signs). 0-23. */
static unsigned cell_of(double const u[3]) {
    int axis = 0;
    for (int i = 1; i < 3; i++) {
        if (fabs(u[i]) > fabs(u[axis])) {
            axis = i;
        }
    }
    int const b = (axis + 1) % 3;
    int const c = (axis + 2) % 3;
    return (unsigned)((axis * 2 + (u[axis] < 0.0 ? 1 : 0)) * 4 + (u[b] < 0.0 ? 2 : 0) + (u[c] < 0.0 ? 1 : 0));
}

static uint8_t coverage_pct(MagCal const *cal) {
    unsigned n = 0U;
    for (unsigned i = 0U; i < MAG_CAL_CELLS; i++) {
        n += cal->cellCount[i] >= MAG_CAL_CELL_MIN ? 1U : 0U;
    }
    return (uint8_t)(n * 100U / MAG_CAL_CELLS);
}

void mag_cal_start(MagCal *cal) {
    memset(cal, 0, sizeof(*cal));
    for (int i = 0; i < 3; i++) {
        cal->min[i] = INFINITY;
        cal->max[i] = -INFINITY;
    }
}

void mag_cal_add(MagCal *cal, float const field_ut[3]) {
    for (int i = 0; i < 3; i++) {
        if (!isfinite(field_ut[i])) {
            return;
        }
    }
    if (cal->haveLast) {
        float step2 = 0.0f;
        for (int i = 0; i < 3; i++) {
            float const d = field_ut[i] - cal->last[i];
            step2 += d * d;
        }
        if (step2 < MAG_CAL_MIN_STEP_UT * MAG_CAL_MIN_STEP_UT) {
            return; /* not moved: not counted, not rejected */
        }
    }
    cal->haveLast = true;
    memcpy(cal->last, field_ut, sizeof(cal->last));

    /* Where it lands on the fitted unit sphere, while there is a fit. */
    double u[3] = {0.0, 0.0, 0.0};
    if (cal->haveFit) {
        double d[3];
        for (int i = 0; i < 3; i++) {
            d[i] = (double)field_ut[i] - cal->origin[i] - cal->fitCentre[i];
        }
        for (int r = 0; r < 3; r++) {
            u[r] = cal->fitUnit[r][0] * d[0] + cal->fitUnit[r][1] * d[1] + cal->fitUnit[r][2] * d[2];
        }
        double const r = sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
        if (coverage_pct(cal) >= MAG_CAL_GATE_COVERAGE_PCT && (r < 1.0 - MAG_CAL_GATE || r > 1.0 + MAG_CAL_GATE)) {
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
    double phi[N];
    double t;
    terms(cal, field_ut, phi, &t);
    int k = 0;
    for (int r = 0; r < N; r++) {
        for (int c = r; c < N; c++) {
            cal->sumPP[k++] += phi[r] * phi[c];
        }
        cal->sumPT[r] += phi[r] * t;
    }
    cal->sumTT += t * t;
    cal->samples++;
    if (cal->haveFit) {
        uint8_t *count = &cal->cellCount[cell_of(u)];
        *count = *count < UINT8_MAX ? (uint8_t)(*count + 1U) : *count;
    }

    /* Only a fit the size of an Earth field places samples: a module
       lying still fits its own noise as a sphere of 1 uT, whose every
       sector "fills" (on the bench, 54 % from not moving it at all). */
    if (cal->samples >= MAG_CAL_MIN_SAMPLES && cal->samples % MAG_CAL_REFIT_EVERY == 0U) {
        cal->haveFit = fit(cal) && s.fit.radius >= (double)MAG_CAL_MIN_RADIUS_UT &&
                       s.fit.radius <= (double)MAG_CAL_MAX_RADIUS_UT;
        if (cal->haveFit) {
            memcpy(cal->fitCentre, s.fit.centre, sizeof(cal->fitCentre));
            memcpy(cal->fitUnit, s.fit.unit, sizeof(cal->fitUnit));
        }
    }
}

/* RMS of each sample's radius against the fit's, in %, from the sums.
   q = (v - c)' a (v - c) is r^2: 1 on the ellipsoid. q is a sum of the
   fit's own terms (and x^2), so its mean and mean square come from the
   sums kept; r - 1 is about (q - 1) / 2. */
static double residual_pct(MagCal const *cal, Fit const *f) {
    double const *c = f->centre;
    double ac[3];
    for (int r = 0; r < 3; r++) {
        ac[r] = f->a[r][0] * c[0] + f->a[r][1] * c[1] + f->a[r][2] * c[2];
    }
    /* q's factors for y^2, z^2, xy, xz, yz, x, y, z, 1, then x^2. */
    double *const alpha = s.alpha;
    alpha[0] = f->a[1][1];
    alpha[1] = f->a[2][2];
    alpha[2] = 2.0 * f->a[0][1];
    alpha[3] = 2.0 * f->a[0][2];
    alpha[4] = 2.0 * f->a[1][2];
    for (int i = 0; i < 3; i++) {
        alpha[5 + i] = -2.0 * ac[i];
    }
    alpha[8] = c[0] * ac[0] + c[1] * ac[1] + c[2] * ac[2];
    alpha[N] = f->a[0][0];
    double const n = cal->sumPP[pp(N - 1, N - 1)];
    double sumQ = alpha[N] * cal->sumPT[N - 1];
    double sumQQ = alpha[N] * alpha[N] * cal->sumTT;
    for (int i = 0; i < N; i++) {
        sumQ += alpha[i] * cal->sumPP[pp(i, N - 1)];
        sumQQ += 2.0 * alpha[N] * alpha[i] * cal->sumPT[i];
        for (int j = 0; j < N; j++) {
            sumQQ += alpha[i] * alpha[j] * cal->sumPP[i <= j ? pp(i, j) : pp(j, i)];
        }
    }
    double const meanSq = (sumQQ - 2.0 * sumQ) / n + 1.0;
    return meanSq > 0.0 ? 100.0 * sqrt(meanSq) / 2.0 : 0.0;
}

void mag_cal_status(MagCal const *cal, MagCalStatus *out) {
    memset(out, 0, sizeof(*out));
    out->coverage_pct = coverage_pct(cal);
    for (unsigned i = 0U; i < MAG_CAL_CELLS; i++) {
        if (cal->cellCount[i] >= MAG_CAL_CELL_MIN) {
            out->cells |= 1UL << i;
        }
    }
    if (fit(cal)) {
        out->fitted = true;
        out->radius_ut = (float)s.fit.radius;
        out->residual_pct = (float)residual_pct(cal, &s.fit);
    }
}

MagCalResult mag_cal_finish(MagCal const *cal, float offset_ut[3], float soft[3][3]) {
    if (cal->samples < MAG_CAL_MIN_SAMPLES) {
        return MAG_CAL_TOO_FEW;
    }
    if (!fit(cal)) {
        return MAG_CAL_NOT_TURNED;
    }
    Fit const *f = &s.fit;
    if (f->radius > (double)MAG_CAL_MAX_RADIUS_UT) {
        return MAG_CAL_FIELD_RANGE;
    }
    /* Smaller than any Earth field: its own noise, lying still. */
    if (f->radius < (double)MAG_CAL_MIN_RADIUS_UT || coverage_pct(cal) < MAG_CAL_MIN_COVERAGE_PCT) {
        return MAG_CAL_NOT_TURNED;
    }
    if (residual_pct(cal, f) > (double)MAG_CAL_MAX_RESIDUAL_PCT) {
        return MAG_CAL_POOR_FIT;
    }
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            float const w = (float)(f->radius * f->unit[r][c]);
            bool const ok = r == c ? w >= MAG_CAL_MIN_SCALE && w <= MAG_CAL_MAX_SCALE : fabsf(w) <= MAG_CAL_MAX_CROSS;
            if (!ok) {
                return MAG_CAL_POOR_FIT;
            }
        }
    }
    for (int r = 0; r < 3; r++) {
        offset_ut[r] = (float)(f->centre[r] + cal->origin[r]);
        for (int c = 0; c < 3; c++) {
            soft[r][c] = (float)(f->radius * f->unit[r][c]);
        }
    }
    return MAG_CAL_OK;
}

/* ---- The flat turn (#180) ---- */

void mag_level_start(MagLevel *level) {
    memset(level, 0, sizeof(*level));
}

void mag_level_add(MagLevel *level, float const boat_ut[3]) {
    for (int i = 0; i < 3; i++) {
        if (!isfinite(boat_ut[i])) {
            return;
        }
    }
    if (level->haveLast) {
        float step2 = 0.0f;
        for (int i = 0; i < 3; i++) {
            float const d = boat_ut[i] - level->last[i];
            step2 += d * d;
        }
        if (step2 < MAG_LEVEL_MIN_STEP_UT * MAG_LEVEL_MIN_STEP_UT) {
            return;
        }
    }
    level->haveLast = true;
    memcpy(level->last, boat_ut, sizeof(level->last));

    double const x = (double)boat_ut[0];
    double const y = (double)boat_ut[1];
    double const z = (double)boat_ut[2];
    double const t = x * x + y * y;
    level->sx += x;
    level->sy += y;
    level->sxx += x * x;
    level->sxy += x * y;
    level->syy += y * y;
    level->st += t;
    level->stx += t * x;
    level->sty += t * y;
    level->stt += t * t;
    level->sz += z;
    level->szz += z * z;
    level->samples++;

    /* The direction as it is: the calibration has the centre near 0,
       close enough for 30 deg sectors. */
    double angle = atan2(y, x);
    if (angle < 0.0) {
        angle += 2.0 * 3.14159265358979;
    }
    unsigned bin = (unsigned)(angle / (2.0 * 3.14159265358979) * (double)MAG_LEVEL_BINS);
    bin = bin < MAG_LEVEL_BINS ? bin : MAG_LEVEL_BINS - 1U;
    level->bins |= (uint16_t)(1U << bin);
}

/* x^2 + y^2 = a x + b y + c through the samples: into abc. */
static bool level_fit(MagLevel const *level, double abc[3]) {
    if (level->samples < 3U) {
        return false;
    }
    double const n = (double)level->samples;
    double const m[9] = {level->sxx, level->sxy, level->sx, level->sxy, level->syy, level->sy, level->sx, level->sy, n};
    memcpy(s.m3, m, sizeof(m));
    s.rhs[0] = level->stx;
    s.rhs[1] = level->sty;
    s.rhs[2] = level->st;
    return solve(s.m3, s.rhs, abc, 3);
}

void mag_level_status(MagLevel const *level, MagLevelStatus *out) {
    memset(out, 0, sizeof(*out));
    unsigned filled = 0U;
    for (unsigned i = 0U; i < MAG_LEVEL_BINS; i++) {
        filled += (level->bins >> i) & 1U;
    }
    out->turned_pct = (uint8_t)(filled * 100U / MAG_LEVEL_BINS);
    out->bins = level->bins;
    if (level->samples > 1U) {
        double const n = (double)level->samples;
        double const meanZ = level->sz / n;
        double const varZ = level->szz / n - meanZ * meanZ;
        out->vertical_spread_ut = (float)(varZ > 0.0 ? sqrt(varZ) : 0.0);
    }
    double abc[3];
    if (!level_fit(level, abc)) {
        return;
    }
    double const cx = abc[0] / 2.0;
    double const cy = abc[1] / 2.0;
    double const r2 = abc[2] + cx * cx + cy * cy;
    if (!(r2 > 0.0)) {
        return;
    }
    double const n = (double)level->samples;
    double const a = abc[0];
    double const b = abc[1];
    double const c = abc[2];
    /* Mean of (t - a x - b y - c)^2, from the sums; r - R is about
       that error over 2R. */
    double const e2 = (level->stt - 2.0 * (a * level->stx + b * level->sty + c * level->st) + a * a * level->sxx +
                       b * b * level->syy + c * c * n + 2.0 * a * b * level->sxy + 2.0 * a * c * level->sx +
                       2.0 * b * c * level->sy) /
                      n;
    out->fitted = true;
    out->centre_ut[0] = (float)cx;
    out->centre_ut[1] = (float)cy;
    out->radius_ut = (float)sqrt(r2);
    out->residual_pct = (float)(e2 > 0.0 ? 100.0 * sqrt(e2) / (2.0 * r2) : 0.0);
}

MagCalResult mag_level_finish(MagLevel const *level, float centre_ut[2]) {
    if (level->samples < MAG_LEVEL_MIN_SAMPLES) {
        return MAG_CAL_TOO_FEW;
    }
    MagLevelStatus st;
    mag_level_status(level, &st);
    if (!st.fitted || st.turned_pct < 100U) {
        return MAG_CAL_NOT_TURNED;
    }
    if (st.radius_ut < MAG_LEVEL_MIN_RADIUS_UT || st.radius_ut > MAG_LEVEL_MAX_RADIUS_UT) {
        return MAG_CAL_FIELD_RANGE;
    }
    float const shift = sqrtf(st.centre_ut[0] * st.centre_ut[0] + st.centre_ut[1] * st.centre_ut[1]);
    if (st.residual_pct > MAG_LEVEL_MAX_RESIDUAL_PCT || st.vertical_spread_ut > MAG_LEVEL_MAX_VERTICAL_SPREAD_UT ||
        shift > MAG_LEVEL_MAX_SHIFT_UT) {
        return MAG_CAL_POOR_FIT;
    }
    centre_ut[0] = st.centre_ut[0];
    centre_ut[1] = st.centre_ut[1];
    return MAG_CAL_OK;
}

bool mag_cal_solve3(float const m[3][3], float const b[3], float x[3]) {
    float const det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                      m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                      m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (fabsf(det) < 1e-9f) {
        return false;
    }
    for (int k = 0; k < 3; k++) {
        float c[3][3];
        for (int r = 0; r < 3; r++) {
            for (int j = 0; j < 3; j++) {
                c[r][j] = j == k ? b[r] : m[r][j];
            }
        }
        x[k] = (c[0][0] * (c[1][1] * c[2][2] - c[1][2] * c[2][1]) - c[0][1] * (c[1][0] * c[2][2] - c[1][2] * c[2][0]) +
                c[0][2] * (c[1][0] * c[2][1] - c[1][1] * c[2][0])) /
               det;
    }
    return true;
}

bool mag_heading_deg(float const field_boat[3], float *heading_deg) {
    float const ahead = field_boat[0];
    float const right = field_boat[1];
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
