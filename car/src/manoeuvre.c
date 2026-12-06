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
            if (mv->off || q.from_lane >= d->lanes) return;
            /* the car ahead of me in my lane is overtaking: don't overtake too, and keep room
             * behind the car it is passing in case it has to drop back in */
            if (q.from_lane == s->lane && d->same_way[q.from_lane] && m->in.where == RELAY_WHERE_AHEAD &&
                m->in.cars_between == 0) {
                d->behind_passer_until = t + MNV_HELP_S;
                if (q.nonce != mv->room_nonce) {
                    mv->room_nonce = q.nonce; mv->room_kept++;
                    send(rl, MNV_ACCEPT, MNV_ACT_KEEP_ROOM, q.from_lane, q.to_lane, q.nonce, s->speed);
                }
                return;
            }
            /* answer only if I am in the lane it wants and coming the other way */
            if (q.to_lane != s->lane || d->same_way[q.from_lane]) return;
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
        if (q.what == MNV_KEEP_GAP || q.what == MNV_STOP || q.what == MNV_FOLLOW) {
            /* a request from the car ahead of me in my lane (or further ahead in it):
             * my decision layer decides, and I answer it */
            if (mv->off || q.from_lane != s->lane || q.from_lane >= d->lanes || !d->same_way[q.from_lane] ||
                m->in.where != RELAY_WHERE_AHEAD) return;
            float dist = relay_msg_dist_m(m);
            if (dist < 0) return;
            int act = 0, why = 0; float arg = 0;
            int between = m->in.cars_between == RELAY_COUNT_NONE ? (int)(dist / (d->car_len + SLOT_SPACING_M)) : m->in.cars_between;
            int yes = decide_request(d, s, t, q.what, q.arg / 10.0f, q.speed_cms / 100.0f, dist, between, &act, &arg, &why);
            int op = yes ? MNV_ACCEPT : MNV_REJECT, code = yes ? act : why;
            if (q.nonce != mv->ans_nonce || op != mv->ans_op || code != mv->ans_code ||
                fabsf(arg - mv->ans_arg) > 2.0f || t - mv->ans_t > 1.0) {
                struct relay_manoeuvre a = { .op = (uint8_t)op, .what = (uint8_t)code, .from_lane = q.from_lane,
                                             .to_lane = q.to_lane, .nonce = q.nonce,
                                             .speed_cms = (uint16_t)(s->speed * 100), .arg = (uint16_t)(arg * 10) };
                relay_reply_send(rl, &a);
                if (q.nonce != mv->ans_nonce || op != mv->ans_op || code != mv->ans_code) {
                    if (yes) mv->ans_accepts++; else mv->ans_rejects++;
                    if (mv->nans_log < 6) {
                        static const char *kind[] = { [MNV_KEEP_GAP] = "KEEP DISTANCE", [MNV_STOP] = "STOP", [MNV_FOLLOW] = "FOLLOW ME" };
                        static const char *rsn[] = { [MNV_R_BRAKING] = "braking", [MNV_R_TOO_FAST] = "too fast for what my lidar sees",
                                                     [MNV_R_RISK] = "risk advisor: too risky now", [MNV_R_NOT_SAFE_NOW] = "not safe now" };
                        if (yes) snprintf(mv->ans_log[mv->nans_log++], sizeof mv->ans_log[0],
                                          "t=%.1f s %s %.0f m from %.0f m ahead: ACCEPT, %s %.0f m", t, kind[q.what], q.arg / 10.0f,
                                          dist, act == MNV_ACT_STOPPING ? "stopping in" : "keeping", arg);
                        else snprintf(mv->ans_log[mv->nans_log++], sizeof mv->ans_log[0],
                                      "t=%.1f s %s %.0f m from %.0f m ahead: REJECT, %s", t, kind[q.what], q.arg / 10.0f,
                                      dist, why < 8 && rsn[why] ? rsn[why] : "-");
                    }
                }
                mv->ans_nonce = q.nonce; mv->ans_op = op; mv->ans_code = code; mv->ans_arg = arg; mv->ans_t = t;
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
        if (relay_request_take(&mv->req, m)) return;         /* KEEP / STOP / FOLLOW: grouped */
        if (q.op == MNV_REJECT && q.what == MNV_R_ONCOMING && mv->pass_nonce && q.nonce == mv->pass_nonce) {
            /* a car is coming the other way in the lane I want to pass in: hold the pass.
             * Group the replies by car: smooth each one's signal strength, estimate how far
             * away it is and when we would meet, and hold at least until then. */
            int k = 0, free_k = -1;
            for (; k < MNV_ONC_MAX && mv->onc[k].origin != m->in.env.origin; k++)
                if (free_k < 0 && (!mv->onc[k].origin || t - mv->onc[k].t > 3.0)) free_k = k;
            if (k == MNV_ONC_MAX) {
                k = free_k < 0 ? 0 : free_k;
                mv->onc[k].origin = m->in.env.origin; mv->onc[k].rssi = m->in.rssi_dbm;
            }
            mv->onc[k].rssi = 0.7f * mv->onc[k].rssi + 0.3f * m->in.rssi_dbm;
            mv->onc[k].speed = q.speed_cms / 100.0f; mv->onc[k].t = t;
            float dist = powf(10.0f, (MNV_RSSI_1M_DBM - mv->onc[k].rssi) / 20.0f);
            float closing = s->speed + mv->onc[k].speed, meet = closing > 1.0f ? dist / closing : 10.0f;
            if (meet > 10.0f) meet = 10.0f;
            double until = t + meet + 0.5;                  /* until we have met, and a little */
            if (until < t + PASS_HOLD_S) until = t + PASS_HOLD_S;
            if (until > d->pass_veto_until) d->pass_veto_until = until;
            if (isnan(d->onc_dist) || dist < d->onc_dist || t - d->onc_t > 0.5) {
                d->onc_dist = dist; d->onc_speed = mv->onc[k].speed; d->onc_t = t;
            }
            if (d->first_veto_t < 0) {
                d->first_veto_t = t;
                mv->first_onc_dist = dist; mv->first_onc_kmh = mv->onc[k].speed * 3.6f; mv->first_onc_meet_s = meet;
            }
            mv->pass_answers++;
            return;
        }
        if (q.op == MNV_ACCEPT && q.what == MNV_ACT_KEEP_ROOM && mv->pass_nonce && q.nonce == mv->pass_nonce) {
            mv->pass_room++;                                 /* the car behind keeps room for me */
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
        if (q.nonce && q.nonce == mv->ans_nonce) {           /* the request I followed is over */
            d->req_gap_until = d->follow_until = d->req_stop_until = 0;
            mv->ans_nonce = 0;
        }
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

int manoeuvre_plan(struct manoeuvre *mv, const char *spec) {
    char buf[256];
    snprintf(buf, sizeof buf, "%s", spec);
    for (char *tok = strtok(buf, ","); tok && mv->nplan < 8; tok = strtok(NULL, ",")) {
        char kind[16]; double at; float m;
        if (sscanf(tok, "%lf:%15[a-z]:%f", &at, kind, &m) != 3) return -1;
        int what = !strcmp(kind, "keep") ? MNV_KEEP_GAP : !strcmp(kind, "stop") ? MNV_STOP
                 : !strcmp(kind, "follow") ? MNV_FOLLOW : 0;
        if (!what) return -1;
        mv->plan[mv->nplan].t = at; mv->plan[mv->nplan].what = what; mv->plan[mv->nplan].arg_m = m;
        mv->nplan++;
    }
    return 0;
}

/* Requests to the cars behind, from the plan: send each when due, repeat it while it stands
 * (STOP every 200 ms, the others every second), end it with DONE when the next one starts.
 * This car stops itself where a STOP says it will. */
static void request_update(struct manoeuvre *mv, struct driving *d, const struct car_sense *s,
                           relay_t *rl, double t) {
    if (mv->next_plan < mv->nplan && t >= mv->plan[mv->next_plan].t && !s->crashed) {
        if (mv->req.nonce) {
            relay_request_done(rl, &mv->req, s->speed);
            if (mv->ndone < 8) mv->done[mv->ndone++] = mv->req;
        }
        mv->req = (struct relay_request){ 0 };
        mv->req_last_tx = -1;
        if (mv->plan[mv->next_plan].what == MNV_STOP) {
            d->req_stop_odo = d->odo + mv->plan[mv->next_plan].arg_m;
            d->req_stop_until = 1e9;
        }
        mv->next_plan++;
    }
    if (mv->next_plan == 0) return;
    int k = mv->next_plan - 1;
    double every = mv->plan[k].what == MNV_STOP ? 0.2 : 1.0;
    if (mv->req_last_tx >= 0 && t - mv->req_last_tx < every) return;
    uint16_t arg = (uint16_t)(mv->plan[k].what == MNV_STOP && !isnan(d->req_stop_odo)
                              ? fmax(0.0, d->req_stop_odo - d->odo) * 10 : mv->plan[k].arg_m * 10);
    if (relay_request_send(rl, &mv->req, (uint8_t)mv->plan[k].what, (uint8_t)s->lane, (uint8_t)s->lane, arg, s->speed) == 0)
        mv->req_last_tx = t;
}

static void request_report(struct relay_request copy) {
    struct relay_request *q = &copy;
    static const char *kind[] = { [MNV_KEEP_GAP] = "KEEP DISTANCE", [MNV_STOP] = "STOP", [MNV_FOLLOW] = "FOLLOW ME" };
    static const char *rsn[] = { [MNV_R_BRAKING] = "braking", [MNV_R_TOO_FAST] = "too fast for what it sees",
                                 [MNV_R_RISK] = "risk advisor", [MNV_R_NOT_SAFE_NOW] = "not safe now" };
    int yes, no;
    relay_request_count(q, &yes, &no);
    printf("manoeuvre: asked the cars behind %s %.0f m (%u times): %d accept, %d reject\n",
           q->what < 7 && kind[q->what] ? kind[q->what] : "?", q->first_arg / 10.0, q->sends, yes, no);
    for (int i = 0; i < q->n; i++) {             /* nearest first */
        int k = i;
        for (int j = i + 1; j < q->n; j++) if (q->r[j].dist_dm < q->r[k].dist_dm) k = j;
        struct relay_reply y = q->r[k];
        q->r[k] = q->r[i]; q->r[i] = y;
        char where[48];
        if (y.where == RELAY_WHERE_BEHIND && y.dist_dm != RELAY_DIST_NONE)
            snprintf(where, sizeof where, "%.0f m behind%s", y.dist_dm / 10.0,
                     y.cars_between == 0 ? ", right behind" : "");
        else snprintf(where, sizeof where, "position unknown");
        if (y.op == MNV_ACCEPT)
            printf("manoeuvre:   car %s: ACCEPT, %s %.0f m (%u answers)\n", where,
                   y.what == MNV_ACT_STOPPING ? "stopping, last said" : "keeping", y.arg / 10.0, y.answers);
        else
            printf("manoeuvre:   car %s: REJECT, %s (%u answers)\n", where,
                   y.what < 8 && rsn[y.what] ? rsn[y.what] : "-", y.answers);
    }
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
    request_update(mv, d, s, rl, t);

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
    for (int i = 0; i < mv->ndone; i++) request_report(mv->done[i]);
    if (mv->req.nonce) request_report(mv->req);
    for (int i = 0; i < mv->nans_log; i++) printf("manoeuvre: request from the car ahead, %s\n", mv->ans_log[i]);
    if (mv->first_ask_t >= 0) {
        printf("manoeuvre: lane blocked, asked to change lane at t=%.2f s: %u requests, %u accepts "
               "(%u while the own lidar saw no gap: waited), %u rejects (no room ahead %u, traffic behind %u, "
               "braking %u, no longer safe %u); ", mv->first_ask_t, mv->requests, mv->accepts,
               mv->accepts_without_gap, mv->rejects, mv->reject_why[MNV_R_NO_ROOM_AHEAD],
               mv->reject_why[MNV_R_TRAFFIC_BEHIND], mv->reject_why[MNV_R_BRAKING], mv->reject_why[MNV_R_NOT_SAFE_NOW]);
        if (mv->merges) printf("CHANGED LANE at t=%.2f s\n", mv->merged_t);
        else printf("gave up (no gap seen), stayed in lane\n");
    }
    if (mv->pass_requests) {
        int cars = 0;
        for (int k = 0; k < MNV_ONC_MAX; k++) cars += mv->onc[k].origin != 0;
        printf("manoeuvre: overtaking: asked the oncoming lane %u times, %u answers from %d oncoming car%s",
               mv->pass_requests, mv->pass_answers, cars, cars == 1 ? "" : "s");
        if (mv->pass_answers)
            printf("; first answer: about %.0f m away, %.0f km/h, meeting in %.1f s (from signal strength)",
                   mv->first_onc_dist, mv->first_onc_kmh, mv->first_onc_meet_s);
        if (mv->pass_room) printf("; the car behind keeps room (%u replies)", mv->pass_room);
        printf("\n");
    }
    if (mv->room_kept)
        printf("manoeuvre: the car ahead was overtaking: kept room behind the car it passed, did not overtake (%u passes)\n",
               mv->room_kept);
    if (mv->onc_answered)
        printf("manoeuvre: oncoming car: told a car wanting to overtake towards me %u times that I am in "
               "that lane%s\n", mv->onc_answered, mv->onc_cautioned ? ", slowed down while it was out in my lane" : "");
    if (mv->helped || mv->refused)
        printf("manoeuvre: helped %u lane changes, refused %u, stopped helping %u (no longer safe)\n",
               mv->helped, mv->refused, mv->stopped_helping);
}
