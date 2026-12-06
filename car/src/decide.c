/* Decision layer: the rules module, and the client for the risk advisor. See include/decide.h. */
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#include "decide.h"
#include "relay.h"

static float clipf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }

void decide_features(const struct driving *d, float v, float range, float f[ADVISOR_NIN]) {
    int seen = !isnan(d->gap) && d->gap < range;
    float gap = seen ? d->gap : range, closing = seen && d->tracking ? d->closing : 0;
    f[0] = v / 30.0f;                                   /* own speed */
    f[1] = gap / (range > 1 ? range : 1);               /* nearest thing ahead, share of what it sees */
    f[2] = clipf(closing / 30.0f, -1, 1);               /* how fast it comes closer */
    f[3] = range / 120.0f;                              /* how far the lidar sees (fog) */
    f[4] = closing > 0 ? clipf(closing / (gap > 1 ? gap : 1), 0, 2) : 0;   /* 1 / time to reach it */
}

float decide_min_gap(const struct driving *d, float v) {
    return v * (d->reaction_s + DECIDE_MARGIN_S) + DECIDE_MARGIN_M;
}

int decide_request(struct driving *d, const struct car_sense *s, double t, int what, float arg_m,
                   float req_v, float dist_m, int between, int *act, float *arg_m_out, int *why) {
    float v = s->speed, risk = isnan(d->risk) ? 0 : d->risk;
    if (s->crashed) { *why = MNV_R_BRAKING; return 0; }
    switch (what) {
    case MNV_KEEP_GAP: {
        /* keeping a bigger gap only ever slows this car: yes, and never less than the rule */
        float gap = arg_m, min = decide_min_gap(d, v);
        if (gap < min) gap = min;
        gap *= 1.0f + risk;                             /* the advisor may add to it */
        if (t >= d->req_gap_until || isnan(d->req_gap_m) || gap > d->req_gap_m) d->req_gap_m = gap;
        d->req_gap_until = t + DECIDE_HOLD_S;
        *act = MNV_ACT_KEEPING; *arg_m_out = d->req_gap_m;
        return 1;
    }
    case MNV_FOLLOW: {
        if (d->braking) { *why = MNV_R_BRAKING; return 0; }
        /* rule: never faster than this car can stop from within what its lidar sees */
        float safe = driving_safe_speed(d, d->lidar_range);
        if (req_v > safe + 0.5f) {
            *why = MNV_R_TOO_FAST;
            driving_caution(d, t, 0);                   /* and it slows to that speed itself */
            return 0;
        }
        if (d->ai && risk > DECIDE_RISK_REJECT) { *why = MNV_R_RISK; return 0; }
        float gap = arg_m, min = decide_min_gap(d, v > req_v ? v : req_v);
        if (gap < min) gap = min;
        gap *= 1.0f + risk;
        d->req_gap_m = gap; d->req_gap_until = t + DECIDE_HOLD_S;
        d->follow_v = req_v; d->follow_until = t + DECIDE_HOLD_S;
        *act = MNV_ACT_KEEPING; *arg_m_out = gap;
        return 1;
    }
    case MNV_STOP: {
        /* stopping is the careful thing: yes. This car's own stop point: behind the
         * requester's, leaving a slot for every car in between (as ChainBreak does). */
        float stop = dist_m + arg_m - (float)(between + 1) * (d->car_len + SLOT_SPACING_M) - STOP_MARGIN_M;
        if (stop < 0.5f) stop = 0.5f;
        double at = d->odo + stop;
        if (t >= d->req_stop_until || isnan(d->req_stop_odo) || at < d->req_stop_odo) d->req_stop_odo = at;
        d->req_stop_until = t + DECIDE_HOLD_S;
        *act = MNV_ACT_STOPPING; *arg_m_out = (float)(d->req_stop_odo - d->odo);
        return 1;
    }
    }
    *why = MNV_R_NOT_SAFE_NOW;
    return 0;
}

void decide_risk(struct driving *d, double t, float risk, float speed) {
    d->risk = risk; d->risk_t = t;
    if (!d->ai || speed < 0) return;
    /* hold to the advisor's speed while it keeps saying so (it answers 10 times a second) */
    d->ai_speed = speed; d->ai_speed_until = t + 2.5 * ADVISOR_PERIOD_S;
    if (!(risk > DECIDE_RISK_SLOW)) return;
    if (d->first_ai_caution_t < 0) d->first_ai_caution_t = t;
    d->ai_cautions++;
}

/* ---- client for the advisor process ---- */
void advisor_init(struct advisor_link *a) {
    *a = (struct advisor_link){ .coid = -1 };
}

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

float advisor_ask(struct advisor_link *a, const float f[ADVISOR_NIN], double t, float *speed) {
    if (a->coid == -1) {
        if (t < a->retry_t) return -1;
        a->retry_t = t + 1.0;
        a->coid = name_open(ADVISOR_NAME, 0);
        if (a->coid == -1) return -1;
    }
    struct advisor_msg m = { .type = ADVISOR_MSG_RISK, .n = ADVISOR_NIN };
    memcpy(m.f, f, sizeof m.f);
    struct advisor_reply r;
    uint64_t to = ADVISOR_TIMEOUT_NS, t0 = now_ns();
    a->asked++;
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &to, NULL);
    if (MsgSend(a->coid, &m, sizeof m, &r, sizeof r) == -1) {
        if (errno == ETIMEDOUT) a->late++;
        else { name_close(a->coid); a->coid = -1; }    /* gone: rules alone until it is back */
        return -1;
    }
    uint64_t ns = now_ns() - t0;
    uint32_t us = (uint32_t)(ns / 1000);
    if (us > a->worst_us) a->worst_us = us;
    a->sum_us += us; a->sum_infer_ns += r.infer_ns; a->replies++;
    /* The advisor's channel (name_attach) has _NTO_CHF_UNBLOCK: when the timeout fires while
     * the advisor is already working on this request, the kernel sends it an unblock pulse
     * and this call stays blocked until it replies. (That pulse arrives at this thread's
     * priority, so even an advisor stuck below a busy app is lifted to finish.) An answer
     * that comes after the deadline is late: the rules decide alone, as promised. */
    if (ns > ADVISOR_TIMEOUT_NS) { a->late++; return -1; }
    a->answered++;
    *speed = r.speed;
    return r.risk;
}

void advisor_report(const struct advisor_link *a) {
    if (!a->asked) return;
    printf("decide: risk advisor asked %u times, answered in time %u, late %u; round trip mean %.0f us, worst %u us; "
           "model %.1f us per answer\n", a->asked, a->answered, a->late,
           a->replies ? (double)a->sum_us / a->replies : 0.0, a->worst_us,
           a->replies ? a->sum_infer_ns / 1e3 / a->replies : 0.0);
}
