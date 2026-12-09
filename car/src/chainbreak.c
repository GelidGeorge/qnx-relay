/* ChainBreak: see include/chainbreak.h. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "chainbreak.h"

#define HAZARD_RESEND_S 0.2
#define DISTRUST_S      10.0
#define POTHOLE_WARN_S  5.0       /* keep warning this long after feeling a pothole */
#define POTHOLE_NEW_S   1.0       /* jolts closer together than this are the same pothole */
#define AXLE_BACK_M     1.0       /* front axle to front bumper */

struct relay_hazard chainbreak_hazard(const struct driving *d, const struct car_sense *s) {
    struct relay_hazard hz = { .origin_lane = s->lane, .origin_westbound = s->westbound,
                               .source = s->crashed || s->broken_down ? RELAY_SRC_SELF : RELAY_SRC_LIDAR };
    hz.kind = s->crashed ? HAZARD_COLLISION : s->broken_down ? HAZARD_BREAKDOWN
            : (d->closing > 0.8f * s->speed ? HAZARD_STOPPED_OBJECT : HAZARD_HARD_BRAKING);
    float gap = s->crashed || s->broken_down || isnan(d->gap) ? 0 : d->gap;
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
                : hz.kind == HAZARD_STOPPED_OBJECT || hz.kind == HAZARD_BREAKDOWN ? SEVERITY_DANGER : SEVERITY_CAUTION;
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
                               .first_caution_t = -1, .jolt_t = -100, .pothole_until = -1,
                               .pothole_last_tx = -1, .first_pothole_t = -1 };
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
        /* who has reported a hazard, and on what evidence: one car's word, or several cars
         * each with its own sensor? (counted for the report; the driving rules above this
         * layer decide what to do with it) */
        if (hz.source < CB_SOURCES) cb->by_source[hz.source]++;
        {
            unsigned k = 0;
            while (k < cb->nwitness && cb->witness[k] != m.in.env.origin) k++;
            if (k == cb->nwitness && k < CB_WITNESS_MAX) cb->witness[cb->nwitness++] = m.in.env.origin;
        }
        if (cb->distrusted && m.in.env.origin == cb->distrusted && t < cb->distrust_until) {
            cb->ignored++;
            continue;
        }
        if (hz.kind == HAZARD_POTHOLE) {
            /* a pothole in this car's lane, somewhere this car knows: ahead in its queue */
            if (m.in.where != RELAY_WHERE_AHEAD || !(hz.lanes_blocked & (1u << s->lane)) || s->crashed) continue;
            float dist = m.in.dist_dm / 10.0f - hz.gap_dm / 10.0f;
            cb->pothole_heard++;
            if (cb->first_pothole_t < 0 && dist > 0) { cb->first_pothole_t = t; cb->first_pothole_dist = dist; }
            driving_pothole(d, dist);
            continue;
        }
        if (m.in.where != RELAY_WHERE_AHEAD) {
            /* not known to be in this car's queue: oncoming traffic, or a car not yet
             * located. If it says this car's lane is blocked, slow down to a speed this car
             * can stop from within what it sees; a car behind (BEHIND) is no concern. */
            cb->heard_unknown++;
            if (m.in.where == RELAY_WHERE_UNKNOWN && hz.severity >= SEVERITY_DANGER &&
                (hz.lanes_blocked & (1u << s->lane)) && !s->crashed && !s->broken_down) {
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

    /* a wheel dropped into a hole: warn the cars behind where it is */
    if (s->jolt && !s->crashed) {
        if (t - cb->jolt_t > POTHOLE_NEW_S) {
            cb->jolt_odo = d->odo; cb->jolt_kmh = s->speed * 3.6f;
            cb->pothole_until = t + POTHOLE_WARN_S; cb->pothole_last_tx = -1;
            d->pothole_odo = NAN;                          /* that one is behind us now */
        }
        cb->jolt_t = t;
    }
    if (t < cb->pothole_until && t - cb->pothole_last_tx >= HAZARD_RESEND_S) {
        float behind = (float)(d->odo - cb->jolt_odo) + AXLE_BACK_M;
        struct relay_hazard hz = { .kind = HAZARD_POTHOLE, .severity = SEVERITY_CAUTION,
                                   .gap_dm = (uint16_t)(behind * 10), .origin_speed_cms = (uint16_t)(s->speed * 100),
                                   .lanes_blocked = (uint8_t)(1u << s->lane), .origin_lane = s->lane,
                                   .origin_westbound = s->westbound, .source = RELAY_SRC_WHEEL };
        if (relay_send_hazard(cb->rl, &hz) == 0) cb->pothole_sent++;
        cb->pothole_last_tx = t;
    }

    /* this car's own hazard: warn the cars behind */
    /* a broken-down car is the hazard itself: it says so for as long as it stands there, so
     * the cars coming up behind hear of it before their lidar can see it */
    int self = s->crashed || s->broken_down;
    if (d->hazard_since < 0 && !self) cb->lanes_seen = 0;            /* hazard over */
    if ((d->hazard_since >= 0 || self) && t - cb->last_tx >= HAZARD_RESEND_S) {
        struct relay_hazard hz = chainbreak_hazard(d, s);
        /* a lane once seen blocked stays reported while the hazard lasts: debris does not
         * move away, but a wreck this car has hit can hide it from its own lidar */
        cb->lanes_seen |= hz.lanes_blocked;
        if (hz.lanes_blocked != cb->lanes_seen) {
            hz.lanes_blocked = cb->lanes_seen;
            if (__builtin_popcount(hz.lanes_blocked) > 1) hz.severity = SEVERITY_CRITICAL;
        }
        if (cb->first_hazard_t < 0) { cb->first_hazard_t = t; cb->first_hazard = hz; }
        if (hz.kind == HAZARD_BREAKDOWN) cb->broken_down = 1;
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
    if (cb->first_hazard_t >= 0 && cb->broken_down)
        printf("chainbreak: this car is broken down in its lane: it warned the cars behind from t=%.3f s "
               "(danger, lanes blocked 0x%x); sending the warning took %.0f us (worst send %.0f us)\n",
               cb->first_hazard_t, cb->first_hazard.lanes_blocked, cb->first_send_ns / 1e3, cb->send_worst_ns / 1e3);
    else if (cb->first_hazard_t >= 0)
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
    if (cb->pothole_sent)
        printf("chainbreak: a wheel felt a pothole (last at %.0f km/h): warned the cars behind %u times\n",
               cb->jolt_kmh, cb->pothole_sent);
    if (cb->first_pothole_t >= 0)
        printf("chainbreak: pothole reported %.0f m ahead at t=%.2f s (%u warnings): slowed to 30 km/h for it\n",
               cb->first_pothole_dist, cb->first_pothole_t, cb->pothole_heard);
    if (cb->first_t >= 0)
        printf("chainbreak: first warning at t=%.3f s, %u hops, hazard %.1f m ahead, %u cars between, "
               "%.0f us inside cars on the way, picked up %.0f us after radio arrival\n",
               cb->first_t, cb->first_hops, cb->first_dist, cb->first_between, (double)cb->first_age_us,
               cb->first_rx_latency_us);
    printf("chainbreak: hazard messages sent %u, heard from cars ahead %u, not known to be ahead %u; "
           "relayd: rx %u dup %u relayed %u, safety send worst %u us, relay worst %u us, beacons %u\n",
           cb->sent, cb->heard, cb->heard_unknown, rs.rx, rs.dup, rs.relayed, rs.safety_tx_worst_us,
           rs.relay_worst_us, rs.tx[RELAY_NORMAL]);
    if (cb->nwitness) {
        static const char *src[CB_SOURCES] = { "unstated", "lidar", "radar", "camera", "wheel sensor", "own state", "driver" };
        printf("chainbreak: hazard reports heard from %u different cars; by evidence:", cb->nwitness);
        for (int i = 0; i < CB_SOURCES; i++) if (cb->by_source[i]) printf(" %s %u", src[i], cb->by_source[i]);
        printf("\n");
    }
    printf("chainbreak: relayd mode 0x%x, bad signatures dropped %u, changed on the way dropped %u, replays dropped %u, "
           "revoked certificates dropped %u, id clashes dropped %u, relayed copies too old to send %u, safety sends refused %u, library reconnects %u\n",
           rs.mode, rs.bad_sig, rs.tampered, rs.stale, rs.revoked, rs.id_clash, rs.expired, rs.denied, relay_reconnects(cb->rl));
}
