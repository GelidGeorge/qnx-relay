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
#define TRACK_HOLD_S       0.3f      /* keep tracking through missed lidar returns (fog) */

struct driving {
    float reaction_s;
    float v0;                 /* cruise speed, taken from the first update */
    float gap, prev_gap;      /* bumper-to-bumper metres to the thing ahead; NAN = none seen */
    double prev_t;
    float closing;            /* m/s, positive = gap shrinking */
    int tracking;             /* closing has a real estimate */
    double hazard_since;      /* sim time hazard first seen by this car's lidar; <0 = none */
    double warned_at;         /* sim time an external warning was accepted; <0 = none */
    int braking;
    double scan_t;
    /* ChainBreak: stop point from Relay hazard warnings (odometer metres), NAN = none */
    double odo, last_t;
    double stop_at;
    float car_len;
};

#define SLOT_SPACING_M   3.0f   /* gap to leave to each stopped car ahead */
#define STOP_MARGIN_M    3.0f
#define CHAINBREAK_MIN_DECEL 2.0f

static inline void driving_init(struct driving *d, float reaction_s) {
    *d = (struct driving){ .reaction_s = reaction_s, .v0 = -1, .gap = NAN, .prev_gap = NAN,
                           .prev_t = -1, .hazard_since = -1, .warned_at = -1,
                           .last_t = -1, .stop_at = NAN, .car_len = 4.5f };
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
    float g = isinf(best) ? NAN : best - car_len / 2;
    if (isnan(g)) {
        /* missed return (fog dropout): keep the track for a moment instead of forgetting
         * the object, so the closing speed is still known when it reappears */
        if (d->prev_t < 0 || t - d->prev_t > TRACK_HOLD_S) {
            d->gap = d->prev_gap = NAN;
            d->closing = 0;
            d->tracking = 0;
        }
        return;
    }
    if (!isnan(d->gap) && d->prev_t >= 0) {
        float dt = (float)(t - d->prev_t);
        float c = (d->gap - g) / (dt > 1e-3f ? dt : 1e-3f);
        d->closing = d->tracking ? 0.6f * d->closing + 0.4f * c : c;   /* first estimate: use it */
        d->tracking = 1;
    }
    d->prev_gap = d->gap;
    d->gap = g;
    d->prev_t = t;
}

/* Is something ahead about to be hit? (from this car's own lidar) */
static inline int driving_hazard(const struct driving *d, float v) {
    if (isnan(d->gap)) return 0;
    float ttc = d->closing > 0.5f ? d->gap / d->closing : INFINITY;
    return ttc < TTC_HAZARD_S || d->gap < 0.3f * v;
}

/* A Relay hazard warning from a car known to be ahead. dist_m: this car's front to the
 * hazard; between: vehicles in between (they will stop first, each needs a slot). */
static inline void driving_warn(struct driving *d, double t, float dist_m, int between) {
    double stop = d->odo + dist_m - between * (d->car_len + SLOT_SPACING_M) - STOP_MARGIN_M;
    if (isnan(d->stop_at) || stop < d->stop_at) d->stop_at = stop;
    if (d->warned_at < 0) d->warned_at = t;
}

static inline float driving_decide(struct driving *d, double t, float v, int crashed) {
    if (d->last_t >= 0) d->odo += v * (t - d->last_t);
    d->last_t = t;
    if (crashed) return 0;
    if (d->v0 < 0) d->v0 = v;
    int hazard = driving_hazard(d, v);
    if (hazard && d->hazard_since < 0) d->hazard_since = t;
    if (!hazard && !d->braking) d->hazard_since = -1;
    int react = d->hazard_since >= 0 && t - d->hazard_since >= d->reaction_s;
    int heard = d->warned_at >= 0 && t - d->warned_at >= REACTION_RELAY_S;
    if (react || heard) d->braking = 1;
    if (d->braking) {
        if (v < 0.05f) return -1.0f;
        if (react || isnan(d->stop_at)) return -MAX_BRAKE;      /* own lidar: full braking */
        /* ChainBreak: brake just hard enough to stop at this car's slot in the queue,
         * and at least hard enough not to hit the car ahead (own lidar). */
        float room = (float)(d->stop_at - d->odo);
        float need = v * v / (2.0f * (room > 0.5f ? room : 0.5f));
        if (!isnan(d->gap) && d->closing > 0) {
            float g = d->gap - 2.0f;
            float n2 = d->closing * d->closing / (2.0f * (g > 0.5f ? g : 0.5f));
            if (n2 > need) need = n2;
        }
        if (need < CHAINBREAK_MIN_DECEL) need = CHAINBREAK_MIN_DECEL;
        return -(need > MAX_BRAKE ? MAX_BRAKE : need);
    }
    float a = CRUISE_GAIN * (d->v0 - v);
    return a > 1 ? 1 : a < -1 ? -1 : a;
}

#endif
