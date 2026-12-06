/* Manoeuvre protocol: see include/manoeuvre.h. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "manoeuvre.h"

static void send(relay_t *rl, int op, int what, int from, int to, uint32_t nonce, float v) {
    struct relay_manoeuvre m = { .op = (uint8_t)op, .what = (uint8_t)what, .from_lane = (uint8_t)from,
                                 .to_lane = (uint8_t)to, .nonce = nonce, .speed_cms = (uint16_t)(v * 100) };
    relay_send_manoeuvre(rl, &m);
}

void manoeuvre_init(struct manoeuvre *mv, int off) {
    *mv = (struct manoeuvre){ .off = off, .want = -1, .first_ask_t = -1, .merged_t = -1, .first_accept_t = -1 };
    srandom((unsigned)time(NULL) ^ (unsigned)getpid());
}

static void stop_helping(struct manoeuvre *mv, struct driving *d) {
    mv->helping = 0;
    d->bias_until = 0;
}

/* May this car help, and how? 0 and *why set: no. */
static int help_action(const struct driving *d, const struct car_sense *s, float requester_x, int *why) {
    if (s->crashed || d->braking) { *why = MNV_R_BRAKING; return 0; }
    if (requester_x < 0) {                                   /* it is behind: move ahead of it */
        if (!isnan(d->gap) && d->gap < MNV_ROOM_AHEAD_M) { *why = MNV_R_NO_ROOM_AHEAD; return 0; }
        return MNV_ACT_SPEED_UP;
    }
    float r = d->rear_near[s->lane];                         /* it is level or ahead: drop back */
    if (!isnan(r) && r < MNV_ROOM_BEHIND_M) { *why = MNV_R_TRAFFIC_BEHIND; return 0; }
    return MNV_ACT_SLOW_DOWN;
}

void manoeuvre_on_msg(struct manoeuvre *mv, struct driving *d, const struct car_sense *s,
                      relay_t *rl, const struct relay_msg *m, double t) {
    struct relay_manoeuvre q;
    if (m->in.env.len < sizeof q) return;
    memcpy(&q, m->payload, sizeof q);
    switch (q.op) {
    case MNV_REQUEST: {
        if (q.what == MNV_PASS || q.what == MNV_PASSING) {   /* someone wants to overtake */
            /* answer only if I am in the lane it wants and coming the other way */
            if (mv->off || q.to_lane != s->lane || q.from_lane >= d->lanes || d->same_way[q.from_lane]) return;
            float rssi = m->in.rssi_dbm;
            if (q.nonce != mv->onc_nonce) {
                mv->onc_nonce = q.nonce; mv->onc_gone = 0; mv->onc_rssi = mv->onc_max = rssi;
            }
            mv->onc_rssi = 0.7f * mv->onc_rssi + 0.3f * rssi;
            if (mv->onc_rssi > mv->onc_max) mv->onc_max = mv->onc_rssi;
            if (mv->onc_rssi < mv->onc_max - MNV_PASSED_DB) mv->onc_gone = 1;
            if (mv->onc_gone) return;                        /* we have gone past each other */
            send(rl, MNV_REJECT, MNV_R_ONCOMING, q.from_lane, q.to_lane, q.nonce, s->speed);
            mv->onc_answered++;
            if (q.what == MNV_PASSING && !s->crashed) {      /* it is in my lane: slow down */
                driving_caution(d, t, (uint8_t)(1u << s->lane));
                mv->onc_cautioned++;
            }
            return;
        }
        /* someone wants into my lane? */
        if (mv->off || q.to_lane != s->lane || q.from_lane >= d->lanes || !d->same_way[q.from_lane]) return;
        float x = d->side_x[q.from_lane];
        if (isnan(x) || fabsf(x) > MNV_NEAR_M) return;       /* not near me */
        int why = 0, act = help_action(d, s, x, &why);
        int fresh = q.nonce != mv->helping, counted = q.nonce == mv->last_counted;
        mv->last_counted = q.nonce;
        if (!act) {
            if (fresh || mv->helping) send(rl, MNV_REJECT, why, q.from_lane, q.to_lane, q.nonce, s->speed);
            if (mv->helping == q.nonce) stop_helping(mv, d);
            if (!counted) mv->refused++;
            return;
        }
        if (fresh || act != mv->help_act) {
            send(rl, MNV_ACCEPT, act, q.from_lane, q.to_lane, q.nonce, s->speed);
            if (!counted) mv->helped++;
        }
        mv->helping = q.nonce; mv->help_act = act; mv->help_from = q.from_lane; mv->help_to = q.to_lane;
        mv->help_last = t;
        d->speed_bias = act == MNV_ACT_SPEED_UP ? HELP_SPEED_MS : -HELP_SPEED_MS;
        d->bias_until = t + MNV_HELP_S;
        return;
    }
    case MNV_ACCEPT:
    case MNV_REJECT:                                         /* an answer to my request? */
        if (q.op == MNV_REJECT && q.what == MNV_R_ONCOMING && mv->pass_nonce && q.nonce == mv->pass_nonce) {
            /* a car is coming the other way in the lane I want to pass in: hold the pass */
            d->pass_veto_until = t + PASS_HOLD_S;
            if (d->first_veto_t < 0) d->first_veto_t = t;
            mv->pass_answers++;
            return;
        }
        if (mv->want < 0 || q.nonce != mv->nonce) return;
        if (q.op == MNV_ACCEPT) {
            mv->accepts++;
            if (mv->first_accept_t < 0) mv->first_accept_t = t;
            if (!driving_gap_clear(d, mv->want)) mv->accepts_without_gap++;
            /* that is all: an ACCEPT never moves this car (only its own lidar does) ... */
            if (mv->naive && !mv->moving) {   /* ... except in the experiment showing why */
                mv->moving = 1;
                d->lane_target = mv->want;
            }
        } else {
            mv->rejects++;
            if (q.what < 8) mv->reject_why[q.what]++;
        }
        return;
    case MNV_DONE:
    case MNV_CANCEL:
        if (mv->helping && q.nonce == mv->helping) stop_helping(mv, d);
        return;
    }
}

/* the lane beside this car, going its way, not reported blocked (nearest first) */
static int pick_lane(const struct driving *d) {
    int best = -1;
    for (int i = 0; i < d->lanes; i++) {
        if (i == d->lane || i == d->shoulder || !d->same_way[i] || (d->lanes_blocked & (1u << i))) continue;
        if (fabsf(d->lane_dy[i]) > 4.5f) continue;           /* only the lane right beside */
        if (best < 0 || fabsf(d->lane_dy[i]) < fabsf(d->lane_dy[best])) best = i;
    }
    return best;
}

/* Overtaking: ask the oncoming lane while this car wants to pass or is passing. */
static void pass_update(struct manoeuvre *mv, struct driving *d, const struct car_sense *s,
                        relay_t *rl, double t) {
    int out = d->passing == 1;
    if (!d->pass_want && !out) {
        if (mv->pass_nonce && d->passing == 0) {             /* finished, or no longer wanted */
            send(rl, MNV_DONE, 0, s->lane, d->pass_lane < 0 ? 0 : d->pass_lane, mv->pass_nonce, s->speed);
            mv->pass_nonce = 0;
        }
        return;
    }
    if (!mv->pass_nonce) { mv->pass_nonce = (uint32_t)random() | 1u; mv->pass_last_tx = -1; }
    if (t - mv->pass_last_tx < MNV_REQUEST_EVERY_S) return;
    int home = out ? d->pass_home : s->lane;
    send(rl, MNV_REQUEST, out ? MNV_PASSING : MNV_PASS, home, d->pass_lane, mv->pass_nonce, s->speed);
    if (d->pass_asked_at < 0) d->pass_asked_at = t;
    mv->pass_requests++;
    mv->pass_last_tx = t;
}

void manoeuvre_update(struct manoeuvre *mv, struct driving *d, const struct car_sense *s,
                      relay_t *rl, double t) {
    if (mv->off) return;
    pass_update(mv, d, s, rl, t);

    /* helper: keep helping only while asked and while still safe */
    if (mv->helping) {
        int why = 0;
        if (t - mv->help_last > MNV_HELP_S) stop_helping(mv, d);
        else if (!help_action(d, s, mv->help_act == MNV_ACT_SPEED_UP ? -1.0f : 1.0f, &why)) {
            send(rl, MNV_REJECT, MNV_R_NOT_SAFE_NOW, mv->help_from, mv->help_to, mv->helping, s->speed);
            mv->stopped_helping++;
            stop_helping(mv, d);
        }
    }

    /* requester */
    int blocked = (d->lanes_blocked & (1u << s->lane)) && (d->warned_at >= 0 || t < d->caution_until);
    if (mv->want < 0) {
        if (!blocked || s->crashed || d->escape || d->hazard_since >= 0 || mv->cancels) return;
        int lane = pick_lane(d);
        if (lane < 0) return;
        mv->want = lane;
        mv->nonce = (uint32_t)random() | 1u;
        mv->asked_at = t; mv->last_tx = -1; mv->moving = 0;
        if (mv->first_ask_t < 0) mv->first_ask_t = t;
    }
    if (s->lane == mv->want) {                               /* arrived */
        send(rl, MNV_DONE, 0, mv->want, mv->want, mv->nonce, s->speed);
        mv->merges++; mv->merged_t = t;
        mv->want = -1; mv->moving = 0;
        driving_lane_changed(d);
        return;
    }
    if (s->crashed || d->escape || (!blocked && !mv->moving) || (!mv->moving && t - mv->asked_at > MNV_GIVE_UP_S)) {
        send(rl, MNV_CANCEL, 0, s->lane, mv->want, mv->nonce, s->speed);
        mv->cancels++;
        mv->want = -1; mv->moving = 0; d->lane_target = -1;
        return;
    }
    if (mv->moving) {
        /* changing lane: give up and stay if something appears beside this car */
        if (!mv->naive && !d->side_clear[mv->want] && fabsf(d->lane_dy[mv->want]) > 1.5f) { mv->moving = 0; d->lane_target = -1; }
        return;
    }
    if (s->speed > 1.0f && driving_gap_clear(d, mv->want)) {  /* own lidar sees the gap: go */
        mv->moving = 1;
        d->lane_target = mv->want;
        return;
    }
    if (t - mv->last_tx >= MNV_REQUEST_EVERY_S) {
        send(rl, MNV_REQUEST, MNV_MAKE_GAP, s->lane, mv->want, mv->nonce, s->speed);
        mv->requests++;
        mv->last_tx = t;
    }
}

void manoeuvre_report(const struct manoeuvre *mv) {
    if (mv->first_ask_t >= 0) {
        printf("manoeuvre: lane blocked, asked to change lane at t=%.2f s: %u requests, %u accepts "
               "(%u while the own lidar saw no gap: waited), %u rejects (no room ahead %u, traffic behind %u, "
               "braking %u, no longer safe %u); ", mv->first_ask_t, mv->requests, mv->accepts,
               mv->accepts_without_gap, mv->rejects, mv->reject_why[MNV_R_NO_ROOM_AHEAD],
               mv->reject_why[MNV_R_TRAFFIC_BEHIND], mv->reject_why[MNV_R_BRAKING], mv->reject_why[MNV_R_NOT_SAFE_NOW]);
        if (mv->merges) printf("CHANGED LANE at t=%.2f s\n", mv->merged_t);
        else printf("gave up (no gap seen), stayed in lane\n");
    }
    if (mv->pass_requests)
        printf("manoeuvre: overtaking: asked the oncoming lane %u times, %u answers from oncoming cars\n",
               mv->pass_requests, mv->pass_answers);
    if (mv->onc_answered)
        printf("manoeuvre: oncoming car: told a car wanting to overtake towards me %u times that I am in "
               "that lane%s\n", mv->onc_answered, mv->onc_cautioned ? ", slowed down while it was out in my lane" : "");
    if (mv->helped || mv->refused)
        printf("manoeuvre: helped %u lane changes, refused %u, stopped helping %u (no longer safe)\n",
               mv->helped, mv->refused, mv->stopped_helping);
}
