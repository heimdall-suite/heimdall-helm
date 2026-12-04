/* PC tests for lib/control/attitude.c (#49). A simulated boat with known
   pitch, roll and heading gives exact gyro and accel readings, to which
   each test adds what it's about: vibration, acceleration, bias, a turn.
   The simulation is written in other terms (Euler angles) than the
   estimator (a vector), so they don't share a mistake. */
#include "attitude.h"

#include <math.h>
#include <stdio.h>

#define PI 3.14159265358979
#define RAD(d) ((d) * PI / 180.0)

static int failures;

static void near(char const *what, double got, double want, double tolerance) {
    bool const ok = fabs(got - want) <= tolerance;
    printf("%s %s: %.3f (want %.3f +- %.3f)\n", ok ? "  ok  " : " FAIL ", what, got, want, tolerance);
    failures += ok ? 0 : 1;
}

static void check(char const *what, bool ok) {
    printf("%s %s\n", ok ? "  ok  " : " FAIL ", what);
    failures += ok ? 0 : 1;
}

static AttitudeConfig const config = {
    .tau_s = 5.0f, .lowpass_hz = 40.0f, .accel_full_g = 0.1f, .accel_zero_g = 0.3f,
    .turn_full_dps = 5.0f, .turn_zero_dps = 30.0f,
};

/* What the boat does at time t. Angles in degrees, acceleration in g along
   the boat's forward and right. */
typedef struct {
    double pitch, roll, pitchRate, rollRate, headingRate, forward_g, right_g;
} Motion;
typedef Motion (*MotionFn)(double t);

typedef struct {
    double hz, bias_dps[3], vibration_hz, vibration_g, vibration_dps;
} Sensor;

typedef struct {
    AttitudeResult last;
    double worstPitch, worstRoll; /* largest error after `settle` */
} Run;

static Run run(AttitudeConfig const *c, Sensor sensor, MotionFn motion, double seconds, double settle) {
    Attitude a;
    attitude_init(&a);
    Run r = {0};
    double const dt = 1.0 / sensor.hz;
    long const steps = (long)(seconds * sensor.hz);
    for (long i = 1; i <= steps; i++) {
        /* The gyro gives the rate over the step: sampled in its middle. */
        Motion const m = motion(((double)i - 0.5) * dt);
        Motion const end = motion((double)i * dt);
        double const ph = RAD(m.roll), th = RAD(m.pitch);
        double const v = sin(2.0 * PI * sensor.vibration_hz * (double)i * dt + 0.7);
        float const gyro[3] = {
            (float)(m.rollRate - m.headingRate * sin(th) + sensor.bias_dps[0] + sensor.vibration_dps * v),
            (float)(m.pitchRate * cos(ph) + m.headingRate * sin(ph) * cos(th) + sensor.bias_dps[1] + sensor.vibration_dps * v),
            (float)(-m.pitchRate * sin(ph) + m.headingRate * cos(ph) * cos(th) + sensor.bias_dps[2] + sensor.vibration_dps * v),
        };
        double const ph2 = RAD(end.roll), th2 = RAD(end.pitch);
        float const accel[3] = {
            (float)(sin(th2) + end.forward_g + sensor.vibration_g * v),
            (float)(-sin(ph2) * cos(th2) + end.right_g + sensor.vibration_g * v),
            (float)(-cos(ph2) * cos(th2) + sensor.vibration_g * v),
        };
        r.last = attitude_update(&a, c, gyro, accel, (float)dt);
        if ((double)i * dt >= settle) {
            r.worstPitch = fmax(r.worstPitch, fabs((double)r.last.pitch_deg - end.pitch));
            r.worstRoll = fmax(r.worstRoll, fabs((double)r.last.roll_deg - end.roll));
        }
    }
    return r;
}

static Sensor const clean = {.hz = 1000.0};

static Motion level(double t) { (void)t; return (Motion){0}; }
static Motion bow_up(double t) { (void)t; return (Motion){.pitch = 20.0}; }
static Motion right_down(double t) { (void)t; return (Motion){.roll = 20.0}; }
static Motion both(double t) { (void)t; return (Motion){.pitch = 15.0, .roll = -25.0}; }
static Motion upside_down(double t) { (void)t; return (Motion){.roll = 180.0}; }
/* Porpoising at 5.4 Hz, as measured on the boat in aoa-boat-controller. */
static Motion porpoise(double t) {
    double const w = 2.0 * PI * 5.4;
    return (Motion){.pitch = 5.0 + 4.0 * sin(w * t), .pitchRate = 4.0 * w * cos(w * t)};
}
static Motion rolling(double t) {
    double const w = 2.0 * PI * 1.5;
    return (Motion){.roll = 20.0 * sin(w * t), .rollRate = 20.0 * w * cos(w * t)};
}
/* Three turns, heeled and bow up: pitch and roll stay, heading turns. */
static Motion heeled_turn(double t) {
    return (Motion){.pitch = 5.0, .roll = 20.0, .headingRate = t > 2.0 ? 90.0 : 0.0};
}
/* A flat 0.5 g turn to the right for 10 s: accel leans, the boat doesn't.
   The boat is pushed to the right, so specific force points right. */
static Motion flat_turn(double t) {
    bool const turning = t > 5.0 && t < 15.0;
    return (Motion){.headingRate = turning ? 60.0 : 0.0, .right_g = turning ? 0.5 : 0.0};
}
static Motion shock(double t) { return (Motion){.forward_g = t > 5.0 && t < 5.05 ? 6.0 : 0.0}; }
static Motion launch(double t) { return (Motion){.forward_g = t > 30.0 && t < 32.0 ? 0.3 : 0.0}; }

static void fixed_positions(void) {
    puts("fixed positions, signs");
    Run r = run(&config, clean, level, 2.0, 0.5);
    near("level pitch", r.last.pitch_deg, 0.0, 0.01);
    near("level roll", r.last.roll_deg, 0.0, 0.01);
    r = run(&config, clean, bow_up, 2.0, 0.5);
    near("bow up pitch", r.last.pitch_deg, 20.0, 0.05);
    near("bow up roll", r.last.roll_deg, 0.0, 0.05);
    r = run(&config, clean, right_down, 2.0, 0.5);
    near("right down pitch", r.last.pitch_deg, 0.0, 0.05);
    near("right down roll", r.last.roll_deg, 20.0, 0.05);
    r = run(&config, clean, both, 2.0, 0.5);
    near("both, pitch", r.last.pitch_deg, 15.0, 0.05);
    near("both, roll", r.last.roll_deg, -25.0, 0.05);
    r = run(&config, clean, upside_down, 2.0, 0.5);
    near("upside down, roll", fabs((double)r.last.roll_deg), 180.0, 0.05);
}

static void gyro_signs(void) {
    puts("gyro alone: accel never trusted after the start");
    for (int axis = 0; axis < 3; axis++) {
        Attitude a;
        attitude_init(&a);
        float const still[3] = {0.0f, 0.0f, 0.0f}, g1[3] = {0.0f, 0.0f, -1.0f}, g5[3] = {0.0f, 0.0f, -5.0f};
        for (int i = 0; i < 1000; i++) {
            attitude_update(&a, &config, still, g1, 0.001f);
        }
        for (int i = 0; i < 200; i++) { /* lets the low-pass reach 5 g, where trust is 0 */
            attitude_update(&a, &config, still, g5, 0.001f);
        }
        float rate[3] = {0.0f, 0.0f, 0.0f};
        rate[axis] = 10.0f;
        AttitudeResult r = {0};
        for (int i = 0; i < 1000; i++) {
            r = attitude_update(&a, &config, rate, g5, 0.001f);
        }
        near(axis == 0 ? "roll right 10 deg: roll" : axis == 1 ? "bow up 10 deg: roll" : "turn: roll", r.roll_deg,
             axis == 0 ? 10.0 : 0.0, 0.05);
        near(axis == 0 ? "roll right 10 deg: pitch" : axis == 1 ? "bow up 10 deg: pitch" : "turn: pitch", r.pitch_deg,
             axis == 1 ? 10.0 : 0.0, 0.05);
        near("trust", r.trust, 0.0, 0.0);
    }
}

static void motion(void) {
    puts("motion");
    double const rates[] = {1000.0, 250.0};
    for (int i = 0; i < 2; i++) {
        Sensor s = clean;
        s.hz = rates[i];
        printf(" at %.0f Hz\n", s.hz);
        near("porpoising 5.4 Hz, worst pitch error", run(&config, s, porpoise, 20.0, 5.0).worstPitch, 0.0, 0.4);
        near("rolling, worst roll error", run(&config, s, rolling, 20.0, 5.0).worstRoll, 0.0, 0.5);
        Run const r = run(&config, s, heeled_turn, 14.0, 2.0);
        near("heeled turn, worst pitch error", r.worstPitch, 0.0, 0.5);
        near("heeled turn, worst roll error", r.worstRoll, 0.0, 0.5);
    }
}

static void disturbances(void) {
    puts("disturbances");
    near("flat 0.5 g turn, 10 s: worst roll error", run(&config, clean, flat_turn, 15.0, 4.0).worstRoll, 0.0, 0.5);
    near("6 g shock for 50 ms: worst pitch error", run(&config, clean, shock, 10.0, 4.0).worstPitch, 0.0, 0.5);
    Sensor s = clean;
    s.bias_dps[0] = s.bias_dps[1] = 0.1;
    Run const r = run(&config, s, level, 60.0, 30.0);
    near("0.1 deg/s bias: pitch error is bias * tau", r.worstPitch, 0.5, 0.05);
    near("0.1 deg/s bias: roll error is bias * tau", r.worstRoll, 0.5, 0.05);
}

/* A known weakness, not a wish: acceleration straight ahead looks like bow
   up, and 0.3 g changes the magnitude by 4 % only, so no gate sees it. The
   numbers are here so that a change in them is noticed. */
static void forward_acceleration(void) {
    puts("0.3 g straight ahead for 2 s (known weakness): worst pitch error");
    float const taus[] = {1.0f, 2.0f, 5.0f, 10.0f};
    double const want[] = {14.5, 10.6, 5.5, 3.0};
    for (int i = 0; i < 4; i++) {
        AttitudeConfig c = config;
        c.tau_s = taus[i];
        char name[32];
        snprintf(name, sizeof(name), "tau %.0f s", (double)taus[i]);
        near(name, run(&c, clean, launch, 40.0, 29.0).worstPitch, want[i], 1.0);
    }
}

/* Engines here run at 22,000-40,000 rpm: 367-667 Hz, the second harmonic
   733-1333 Hz. The worst angle error found over a range. No filter in the
   chip is simulated: what comes through is what the chip must remove. */
static double worst_vibration(double hz, double from, double to, double g, double dps) {
    double worst = 0.0;
    for (double f = from; f <= to; f += 1.0) {
        Sensor const s = {.hz = hz, .vibration_hz = f, .vibration_g = g, .vibration_dps = dps};
        Run const r = run(&config, s, level, 25.0, 20.0);
        worst = fmax(worst, fmax(r.worstPitch, r.worstRoll));
    }
    return worst;
}

static void vibration(void) {
    puts("engine vibration 0.5 g and 20 deg/s, no filter in the chip");
    near("1000 Hz, 367-667 Hz", worst_vibration(1000.0, 367.0, 667.0, 0.5, 20.0), 0.0, 0.6);
    /* A frequency equal to the sample rate, or a multiple of it, becomes a
       constant, and nothing after sampling can remove that. */
    check("1000 Hz: 1000 Hz (2nd harmonic at 30,000 rpm) needs the chip's filter (known)",
          worst_vibration(1000.0, 1000.0, 1000.0, 0.5, 20.0) > 5.0);
    check("250 Hz: 500 Hz (30,000 rpm) needs the chip's filter (known)",
          worst_vibration(250.0, 500.0, 500.0, 0.5, 20.0) > 5.0);
    puts(" with 1/150 left by the chip's filter");
    near("250 Hz, 367-667 Hz", worst_vibration(250.0, 367.0, 667.0, 0.5 / 150.0, 20.0 / 150.0), 0.0, 1.0);
    near("1000 Hz, 733-1333 Hz", worst_vibration(1000.0, 733.0, 1333.0, 0.5 / 150.0, 20.0 / 150.0), 0.0, 1.0);
}

static void start_and_faults(void) {
    puts("start, faults");
    Attitude a;
    attitude_init(&a);
    float const still[3] = {0.0f, 0.0f, 0.0f}, up10[3] = {0.17365f, 0.0f, -0.98481f};
    AttitudeResult r = attitude_update(&a, &config, still, up10, 0.001f);
    check("not valid on the first sample", !r.valid);
    int n = 1;
    while (!r.valid && n < 5000) {
        r = attitude_update(&a, &config, still, up10, 0.001f);
        n++;
    }
    near("valid after, ms", n, 200.0, 2.0);
    near("and right at once: pitch", r.pitch_deg, 10.0, 0.1);

    float const nan3[3] = {NAN, 0.0f, 0.0f}, inf3[3] = {0.0f, INFINITY, 0.0f};
    struct { char const *name; float const *gyro, *accel; float dt; } const bad[] = {
        {"NaN gyro", nan3, up10, 0.001f},  {"NaN accel", still, nan3, 0.001f}, {"infinite gyro", inf3, up10, 0.001f},
        {"infinite accel", still, inf3, 0.001f}, {"dt 0", still, up10, 0.0f}, {"dt negative", still, up10, -0.001f},
        {"dt too long", still, up10, 0.5f}, {"dt NaN", still, up10, NAN},
    };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        r = attitude_update(&a, &config, bad[i].gyro, bad[i].accel, bad[i].dt);
        char name[64];
        snprintf(name, sizeof(name), "%s: not valid", bad[i].name);
        check(name, !r.valid && r.pitch_deg == 0.0f && r.roll_deg == 0.0f);
        for (int j = 0; j < 400; j++) {
            r = attitude_update(&a, &config, still, up10, 0.001f);
        }
        snprintf(name, sizeof(name), "%s: recovers, pitch", bad[i].name);
        near(name, r.valid ? (double)r.pitch_deg : -999.0, 10.0, 0.1);
    }

    attitude_init(&a);
    float const none[3] = {0.0f, 0.0f, 0.0f};
    for (int i = 0; i < 2000; i++) {
        r = attitude_update(&a, &config, still, none, 0.001f);
    }
    check("free fall from the start: never valid, no NaN", !r.valid && r.pitch_deg == r.pitch_deg);
}

static void gyro_only_start(Attitude *a) {
    float const still[3] = {0.0f, 0.0f, 0.0f}, g1[3] = {0.0f, 0.0f, -1.0f}, g5[3] = {0.0f, 0.0f, -5.0f};
    attitude_init(a);
    for (int i = 0; i < 1000; i++) {
        attitude_update(a, &config, still, g1, 0.001f);
    }
    for (int i = 0; i < 200; i++) {
        attitude_update(a, &config, still, g5, 0.001f);
    }
}

static void details(void) {
    puts("details");
    float const still[3] = {0.0f, 0.0f, 0.0f}, g1[3] = {0.0f, 0.0f, -1.0f}, g5[3] = {0.0f, 0.0f, -5.0f};
    Attitude a;
    AttitudeResult r = {0};

    gyro_only_start(&a);
    float const rolling10[3] = {100.0f, 0.0f, 0.0f};
    for (int i = 0; i < 17000; i++) {
        r = attitude_update(&a, &config, rolling10, g5, 0.001f);
    }
    /* 1700 deg = 4 turns and 260 deg = -100. */
    near("gyro scale: 1700 deg of roll", r.roll_deg, -100.0, 0.5);
    near("'up' still has length 1", sqrt((double)(a.up[0] * a.up[0] + a.up[1] * a.up[1] + a.up[2] * a.up[2])), 1.0, 1e-4);

    /* Reset in the middle of a hit: the first samples are far off. */
    attitude_init(&a);
    float const off[3] = {0.5f, 0.0f, -0.85f};
    for (int i = 0; i < 20; i++) {
        attitude_update(&a, &config, still, off, 0.001f);
    }
    for (int i = 0; i < 1000; i++) {
        r = attitude_update(&a, &config, still, g1, 0.001f);
    }
    near("20 ms of 30 deg wrong at the start, 1 s later", r.pitch_deg, 0.0, 1.5);

    /* A fault throws the old angle away: the boat may have moved. */
    float const up30[3] = {0.5f, 0.0f, -0.8660254f};
    for (int i = 0; i < 10000; i++) {
        attitude_update(&a, &config, still, g1, 0.001f);
    }
    attitude_update(&a, &config, still, up30, 0.5f);
    for (int i = 0; i < 400; i++) {
        r = attitude_update(&a, &config, still, up30, 0.001f);
    }
    near("moved 30 deg during a gap, 0.4 s later", r.pitch_deg, 30.0, 0.1);
}

int main(void) {
    details();
    fixed_positions();
    gyro_signs();
    motion();
    disturbances();
    forward_acceleration();
    vibration();
    start_and_faults();
    printf("%d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
