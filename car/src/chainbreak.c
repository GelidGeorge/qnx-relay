/* ChainBreak: see include/chainbreak.h. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "chainbreak.h"

#define HAZARD_RESEND_S 0.2

void chainbreak_stop_dist(const struct relay_msg *m, float car_len, float *dist_m, int *between) {
    struct relay_hazard hz;
    memcpy(&hz, m->payload, sizeof hz);
    *dist_m = m->in.dist_dm / 10.0f + hz.gap_dm / 10.0f;
    *between = m->in.cars_between != RELAY_COUNT_NONE ? m->in.cars_between
             : (int)(m->in.dist_dm / 10.0f / (car_len + SLOT_SPACING_M));
    if (hz.gap_dm > 0) (*between)++;     /* the warning car itself also stops before the hazard */
}

int chainbreak_open(struct chainbreak *cb) {
    *cb = (struct chainbreak){ .last_tx = -1, .first_hazard_t = -1, .first_t = -1, .first_dist = NAN };
    cb->rl = relay_open();
    if (!cb->rl) return -1;
    return relay_subscribe(cb->rl, RELAY_T_HAZARD, RELAY_T_HAZARD);
}

void chainbreak_update(struct chainbreak *cb, struct driving *d, const struct car_sense *s) {
    double t = s->t_ns / 1e9;
    d->car_len = s->car_length_cm / 100.0f;

    /* warnings from other cars */
    struct relay_msg m;
    while (relay_recv(cb->rl, &m, 0) >= (ssize_t)sizeof(struct relay_hazard)) {
        if (m.in.where != RELAY_WHERE_AHEAD) { cb->heard_unknown++; continue; }
        cb->heard++;
        float dist; int between;
        chainbreak_stop_dist(&m, d->car_len, &dist, &between);
        if (cb->first_t < 0) {
            cb->first_t = t; cb->first_hops = m.in.env.hops; cb->first_dist = dist;
            cb->first_between = (unsigned)between; cb->first_age_us = m.in.env.age_us;
            cb->first_rx_latency_us = (car_now_ns() - m.in.rx_mono_ns) / 1e3f;
        }
        if (!s->crashed) driving_warn(d, t, dist, between);
    }

    /* this car's own hazard: warn the cars behind */
    if ((d->hazard_since >= 0 || s->crashed) && t - cb->last_tx >= HAZARD_RESEND_S) {
        int kind = s->crashed ? HAZARD_COLLISION
                 : (d->closing > 0.8f * s->speed ? HAZARD_STOPPED_OBJECT : HAZARD_HARD_BRAKING);
        if (cb->first_hazard_t < 0) cb->first_hazard_t = t;
        uint64_t t0 = car_now_ns();
        if (relay_send_hazard(cb->rl, kind, s->crashed || isnan(d->gap) ? 0 : d->gap, d->closing, s->speed) == 0)
            cb->sent++;
        uint64_t took = car_now_ns() - t0;            /* how long the send call blocked */
        if (took > cb->send_worst_ns) cb->send_worst_ns = took;
        if (cb->sent == 1 && !cb->first_send_ns) cb->first_send_ns = took;
        cb->last_tx = t;
    }
}

void chainbreak_report(struct chainbreak *cb) {
    struct relay_stats rs;
    if (relay_get_stats(cb->rl, &rs) != 0) memset(&rs, 0, sizeof rs);
    if (cb->first_hazard_t >= 0)
        printf("chainbreak: own lidar saw danger at t=%.3f s; sending the warning took %.0f us "
               "(worst send %.0f us)\n", cb->first_hazard_t, cb->first_send_ns / 1e3, cb->send_worst_ns / 1e3);
    if (cb->first_t >= 0)
        printf("chainbreak: first warning at t=%.3f s, %u hops, hazard %.1f m ahead, %u cars between, "
               "%.0f us inside cars on the way, picked up %.0f us after radio arrival\n",
               cb->first_t, cb->first_hops, cb->first_dist, cb->first_between, (double)cb->first_age_us,
               cb->first_rx_latency_us);
    printf("chainbreak: hazard messages sent %u, heard from cars ahead %u, not known to be ahead %u; "
           "relayd: rx %u dup %u relayed %u, safety send worst %u us, relay worst %u us, beacons %u\n",
           cb->sent, cb->heard, cb->heard_unknown, rs.rx, rs.dup, rs.relayed, rs.safety_tx_worst_us,
           rs.relay_worst_us, rs.tx[RELAY_NORMAL]);
    printf("chainbreak: relayd mode 0x%x, bad signatures dropped %u, replays dropped %u, "
           "relayed copies too old to send %u, safety sends refused %u, library reconnects %u\n",
           rs.mode, rs.bad_sig, rs.stale, rs.expired, rs.denied, relay_reconnects(cb->rl));
}
