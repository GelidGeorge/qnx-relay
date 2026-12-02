/* Baseline driving logic shared by the car programs (header-only).
 * Finds the nearest thing ahead in the lidar scan, tracks how fast the gap closes,
 * and turns that into brake/throttle with a reaction delay. Mirrors sim/stub_car.py.
 */
#ifndef DRIVING_H
#define DRIVING_H
#include <math.h>
#include "carlink.h"

#define REACTION_HUMAN_S   1.2f
#define REACTION_AEB_S     0.25f
#define REACTION_RELAY_S   0.05f     /* automatic braking on a Relay warning */
#define MAX_BRAKE          7.0f
#define CRUISE_GAIN        0.5f
#define TTC_HAZARD_S       2.5f      /* time to collision that counts as a hazard */

struct driving {
    float reaction_s;
    float v0;                 /* cruise speed, taken from the first update */
    float gap, prev_gap;      /* bumper-to-bumper metres to the thing ahead; NAN = none seen */
    double prev_t;
    float closing;            /* m/s, positive = gap shrinking */
    double hazard_since;      /* sim time hazard first seen by this car's lidar; <0 = none */
    double warned_at;         /* sim time an external warning was accepted; <0 = none */
    int braking;
    double scan_t;
};

static inline void driving_init(struct driving *d, float reaction_s) {
    *d = (struct driving){ .reaction_s = reaction_s, .v0 = -1, .gap = NAN, .prev_gap = NAN,
                           .prev_t = -1, .hazard_since = -1, .warned_at = -1 };
}

/* Nearest return within +/-10 degrees of straight ahead and within 1.2 m sideways. */
static inline void driving_on_scan(struct driving *d, const struct car_lidar *l, float car_len) {
    int n = l->beams;
    float best = INFINITY;
    for (int dk = -2; dk <= 2; dk++) {
        int k = (dk + n) % n;
        float r = l->range_cm[k] / 100.0f;
        if (r <= 0) continue;
        float th = 2.0f * (float)M_PI * k / n;
        if (fabsf(r * sinf(th)) < 1.2f) {
            float fwd = r * cosf(th);
            if (fwd < best) best = fwd;
        }
    }
    double t = l->t_ns / 1e9;
    d->prev_gap = d->gap;
    d->gap = isinf(best) ? NAN : best - car_len / 2;
    if (!isnan(d->gap) && !isnan(d->prev_gap) && d->prev_t >= 0) {
        float dt = (float)(t - d->prev_t);
        float c = (d->prev_gap - d->gap) / (dt > 1e-3f ? dt : 1e-3f);
        d->closing = 0.6f * d->closing + 0.4f * c;
    } else if (isnan(d->gap)) {
        d->closing = 0;
    }
    d->prev_t = t;
}

/* Is something ahead about to be hit? (from this car's own lidar) */
static inline int driving_hazard(const struct driving *d, float v) {
    if (isnan(d->gap)) return 0;
    float ttc = d->closing > 0.5f ? d->gap / d->closing : INFINITY;
    return ttc < TTC_HAZARD_S || d->gap < 0.3f * v;
}

static inline float driving_decide(struct driving *d, double t, float v, int crashed) {
    if (crashed) return 0;
    if (d->v0 < 0) d->v0 = v;
    int hazard = driving_hazard(d, v);
    if (hazard && d->hazard_since < 0) d->hazard_since = t;
    if (!hazard && !d->braking) d->hazard_since = -1;
    int react = d->hazard_since >= 0 && t - d->hazard_since >= d->reaction_s;
    int heard = d->warned_at >= 0 && t - d->warned_at >= REACTION_RELAY_S;
    if (react || heard) d->braking = 1;
    if (d->braking) return v < 0.05f ? -1.0f : -MAX_BRAKE;
    float a = CRUISE_GAIN * (d->v0 - v);
    return a > 1 ? 1 : a < -1 ? -1 : a;
}

#endif
