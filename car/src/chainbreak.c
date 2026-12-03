/* ChainBreak: see include/chainbreak.h. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "chainbreak.h"

#define HAZARD_RESEND_S 0.2
#define DISTRUST_S      10.0

struct relay_hazard chainbreak_hazard(const struct driving *d, const struct car_sense *s) {
    struct relay_hazard hz = { .origin_lane = s->lane, .origin_westbound = s->westbound };
    hz.kind = s->crashed ? HAZARD_COLLISION
            : (d->closing > 0.8f * s->speed ? HAZARD_STOPPED_OBJECT : HAZARD_HARD_BRAKING);
    float gap = s->crashed || isnan(d->gap) ? 0 : d->gap;
    hz.gap_dm = (uint16_t)(gap * 10);
    hz.closing_cms = (uint16_t)(d->closing > 0 ? d->closing * 100 : 0);
    hz.origin_speed_cms = (uint16_t)(s->speed * 100);
    /* lanes blocked: this car's own lane unless traffic is only braking, plus every other
     * lane where the lidar sees something standing still ahead (not the shoulder: a car
     * parked there blocks nobody) */
    hz.lanes_blocked = d->lanes_stopped;
    if (d->shoulder >= 0) hz.lanes_blocked &= (uint8_t)~(1u << d->shoulder);
    if (hz.kind != HAZARD_HARD_BRAKING) hz.lanes_blocked |= (uint8_t)(1u << s->lane);
    int lanes = __builtin_popcount(hz.lanes_blocked);
    hz.severity = hz.kind == HAZARD_COLLISION || lanes > 1 ? SEVERITY_CRITICAL
                : hz.kind == HAZARD_STOPPED_OBJECT ? SEVERITY_DANGER : SEVERITY_CAUTION;
    return hz;
}

void chainbreak_stop_dist(const struct relay_msg *m, float car_len, float *dist_m, int *between) {
    struct relay_hazard hz;
    memcpy(&hz, m->payload, sizeof hz);
    *dist_m = m->in.dist_dm / 10.0f + hz.gap_dm / 10.0f;
    *between = m->in.cars_between != RELAY_COUNT_NONE ? m->in.cars_between
             : (int)(m->in.dist_dm / 10.0f / (car_len + SLOT_SPACING_M));
    if (hz.gap_dm > 0) (*between)++;     /* the warning car itself also stops before the hazard */
}

int chainbreak_open(struct chainbreak *cb) {
    *cb = (struct chainbreak){ .last_tx = -1, .first_hazard_t = -1, .first_t = -1, .first_dist = NAN,
                               .first_caution_t = -1 };
    manoeuvre_init(&cb->mv, 0);
    cb->rl = relay_open();
    if (!cb->rl) return -1;
    return relay_subscribe(cb->rl, RELAY_T_HAZARD, RELAY_T_MANOEUVRE);
}

void chainbreak_update(struct chainbreak *cb, struct driving *d, const struct car_sense *s) {
    double t = s->t_ns / 1e9;

    /* the sense check found the nearest warning false: ignore its sender for a while */
    if (d->withdrawn) {
        d->withdrawn = 0;
        cb->distrusted = cb->warn_origin; cb->distrust_until = t + DISTRUST_S;
        if (!cb->caught++) { cb->caught_t = t; }
    }

    /* warnings from other cars */
    struct relay_msg m;
    ssize_t n;
    while ((n = relay_recv(cb->rl, &m, 0)) >= 0) {
        if (m.in.env.type == RELAY_T_MANOEUVRE) { manoeuvre_on_msg(&cb->mv, d, s, cb->rl, &m, t); continue; }
        if (m.in.env.type != RELAY_T_HAZARD || n < (ssize_t)sizeof(struct relay_hazard)) continue;
        struct relay_hazard hz;
        memcpy(&hz, m.payload, sizeof hz);
        if (cb->distrusted && m.in.env.origin == cb->distrusted && t < cb->distrust_until) {
            cb->ignored++;
            continue;
        }
        if (m.in.where != RELAY_WHERE_AHEAD) {
            /* not known to be in this car's queue: oncoming traffic, or a car not yet
             * located. If it says this car's lane is blocked, slow down to a speed this car
             * can stop from within what it sees; a car behind (BEHIND) is no concern. */
            cb->heard_unknown++;
            if (m.in.where == RELAY_WHERE_UNKNOWN && hz.severity >= SEVERITY_DANGER &&
                (hz.lanes_blocked & (1u << s->lane)) && !s->crashed) {
                if (cb->first_caution_t < 0) cb->first_caution_t = t;
                cb->cautioned++;
                driving_caution(d, t, hz.lanes_blocked);
            }
            continue;
        }
        cb->heard++;
        float dist; int between;
        chainbreak_stop_dist(&m, d->car_len, &dist, &between);
        if (cb->first_t < 0) {
            cb->first_t = t; cb->first_hops = m.in.env.hops; cb->first_dist = dist;
            cb->first_between = (unsigned)between; cb->first_age_us = m.in.env.age_us;
            cb->first_rx_latency_us = (car_now_ns() - m.in.rx_mono_ns) / 1e3f;
        }
        if (hz.lanes_blocked && !(hz.lanes_blocked & (1u << s->lane))) {
            /* the hazard blocks other lanes, not this car's: do not overtake into them,
             * no need to stop (this car's own lidar still guards its own lane) */
            d->lanes_blocked |= hz.lanes_blocked;
            if (d->warned_at < 0 && d->caution_until < 0) d->caution_until = 0;   /* no-overtake flag */
            continue;
        }
        if (!s->crashed) {
            double before = d->hazard_odo;
            driving_warn(d, t, dist, between, hz.lanes_blocked);
            if (d->hazard_odo != before) cb->warn_origin = m.in.env.origin;
        }
    }

    manoeuvre_update(&cb->mv, d, s, cb->rl, t);

    /* this car's own hazard: warn the cars behind */
    if (d->hazard_since < 0 && !s->crashed) cb->lanes_seen = 0;      /* hazard over */
    if ((d->hazard_since >= 0 || s->crashed) && t - cb->last_tx >= HAZARD_RESEND_S) {
        struct relay_hazard hz = chainbreak_hazard(d, s);
        /* a lane once seen blocked stays reported while the hazard lasts: debris does not
         * move away, but a wreck this car has hit can hide it from its own lidar */
        cb->lanes_seen |= hz.lanes_blocked;
        if (hz.lanes_blocked != cb->lanes_seen) {
            hz.lanes_blocked = cb->lanes_seen;
            if (__builtin_popcount(hz.lanes_blocked) > 1) hz.severity = SEVERITY_CRITICAL;
        }
        if (cb->first_hazard_t < 0) { cb->first_hazard_t = t; cb->first_hazard = hz; }
        uint64_t t0 = car_now_ns();
        if (relay_send_hazard(cb->rl, &hz) == 0)
            cb->sent++;
        uint64_t took = car_now_ns() - t0;            /* how long the send call blocked */
        if (took > cb->send_worst_ns) cb->send_worst_ns = took;
        if (cb->sent == 1 && !cb->first_send_ns) cb->first_send_ns = took;
        cb->last_tx = t;
    }
}

void chainbreak_report(struct chainbreak *cb) {
    manoeuvre_report(&cb->mv);
    struct relay_stats rs;
    if (relay_get_stats(cb->rl, &rs) != 0) memset(&rs, 0, sizeof rs);
    static const char *sev[] = { "?", "caution", "danger", "critical" };
    if (cb->first_hazard_t >= 0)
        printf("chainbreak: own lidar saw danger at t=%.3f s (%s, lanes blocked 0x%x); sending the warning "
               "took %.0f us (worst send %.0f us)\n", cb->first_hazard_t,
               sev[cb->first_hazard.severity <= 3 ? cb->first_hazard.severity : 0], cb->first_hazard.lanes_blocked,
               cb->first_send_ns / 1e3, cb->send_worst_ns / 1e3);
    if (cb->first_caution_t >= 0)
        printf("chainbreak: hazard in this car's lane, position unknown: caution from t=%.3f s "
               "(%u warnings)\n", cb->first_caution_t, cb->cautioned);
    if (cb->caught)
        printf("chainbreak: SENSE CHECK: own lidar saw the warned spot clear at t=%.3f s: warning "
               "dropped, sender ignored (%u false warnings caught, %u more ignored)\n",
               cb->caught_t, cb->caught, cb->ignored);
    if (cb->first_t >= 0)
        printf("chainbreak: first warning at t=%.3f s, %u hops, hazard %.1f m ahead, %u cars between, "
               "%.0f us inside cars on the way, picked up %.0f us after radio arrival\n",
               cb->first_t, cb->first_hops, cb->first_dist, cb->first_between, (double)cb->first_age_us,
               cb->first_rx_latency_us);
    printf("chainbreak: hazard messages sent %u, heard from cars ahead %u, not known to be ahead %u; "
           "relayd: rx %u dup %u relayed %u, safety send worst %u us, relay worst %u us, beacons %u\n",
           cb->sent, cb->heard, cb->heard_unknown, rs.rx, rs.dup, rs.relayed, rs.safety_tx_worst_us,
           rs.relay_worst_us, rs.tx[RELAY_NORMAL]);
    printf("chainbreak: relayd mode 0x%x, bad signatures dropped %u, changed on the way dropped %u, replays dropped %u, "
           "relayed copies too old to send %u, safety sends refused %u, library reconnects %u\n",
           rs.mode, rs.bad_sig, rs.tampered, rs.stale, rs.expired, rs.denied, relay_reconnects(cb->rl));
}
