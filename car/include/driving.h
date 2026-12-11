/* Baseline driving logic shared by the car programs (header-only).
 * Finds the nearest thing ahead in the lidar scan, tracks how fast the gap closes,
 * and turns that into brake/throttle with a reaction delay. ChainBreak adds, from Relay
 * warnings (see chainbreak.h):
 *   - a stop point: this car's slot in the queue (driving_warn)
 *   - escape: if the car cannot stop in time even braking fully, steer onto the hard
 *     shoulder when the lidar shows it clear and no warning says it is blocked
 *   - caution: a hazard blocking this car's lane whose position is unknown (for example
 *     reported by oncoming traffic) slows the car to a speed it can stop from within
 *     what its lidar sees (driving_caution)
 *   - sense check: a warning is a claim about the road. When this car's own lidar can see
 *     the claimed spot and sees its lane empty there and well past it for half a second
 *     (in thick fog it never can, and the warning stands), the claim was
 *     false (a hacked car lying): the car drops it and drives on (driving_sense_check).
 *     Only the car's own sensors can withdraw a warning, never another message.
 *   - potholes (driving_pothole): a Relay warning places a pothole ahead in this car's
 *     lane; the car slows to POTHOLE_SPEED_MS by the time it reaches it, then speeds up
 *     again. Lidar can't see a hole, so there is nothing to check the warning against:
 *     a false one costs a few seconds at 30 km/h.
 *   - overtaking (driver -P, driving_pass): a driver stuck behind slower traffic on a
 *     two-way road pulls out into the oncoming lane when its own lidar sees that lane
 *     clear. In fog it sees only 35 m of it. With Relay it first asks the oncoming lane
 *     (manoeuvre.h); an oncoming car's answer holds the pass. Silence never allows one.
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
#define LANE_HALF_M        1.5f      /* a lidar return this close to a lane's centre is in it */
#define LANE_LOOK_M        40.0f     /* how far ahead to look along each lane */
#define CAUTION_HOLD_S     3.0f      /* caution lasts this long after the last warning */
#define RESUME_S           1.0       /* braked on its own lidar: drive on once the vehicle ahead
                                        has pulled away (or gone from view) for this long */
#define RESUME_LEAD_MS     2.0f      /* ... "pulled away": faster than this, gap opening, and
                                        speeding up all the while (a queue moving off; a wreck
                                        pushed along by a crash slows down instead) */
#define SEEN_STILL_MS      2.0f      /* below this the thing ahead counts as standing still */
#define CAUTION_DECEL      3.0f      /* slowing down for caution: firm, not an emergency */
#define CAUTION_BRAKE      6.0f      /* braking assumed when working out the safe speed */
#define CHECK_VIEW         0.8f      /* sense check: only trust the lidar within 80% of its range */
#define CHECK_CLEAR_M      25.0f     /* ... and seeing the lane empty this far past the claimed spot
                                        (more than any error in where the spot is worked out) */
#define CHECK_SCANS        10        /* ... for this many scans in a row (0.5 s at 20 Hz) */
#define SIDE_MARGIN_M      6.0f      /* lane change: room to leave ahead of and behind this car */
#define REAR_SAFE_S        1.5f      /* ... and a car coming up behind must be this many seconds away */
#define HELP_SPEED_MS      4.0f      /* a helper speeds up or slows down by at most this much */
#define POTHOLE_SPEED_MS   8.3f      /* speed to cross a reported pothole at (30 km/h) */
#define POTHOLE_DECEL_MAX  5.0f      /* firm braking, not an emergency stop */
#define FOLLOW_GAP_M       15.0f     /* overtaking driver: follows slower traffic this far back */
#define PASS_SLOWER_MS     3.0f      /* ... and passes traffic this much slower than it wants */
#define PASS_AFTER_S       1.0       /* ... after following it this long */
#define PASS_LOOK_M        30.0f     /* ... when it is this close ahead */
#define PASS_ACCEL         2.5f      /* accelerating while passing */
#define PASS_RETURN_M      12.0f     /* back into its own lane once the passed car is this far behind */
#define PASS_ASK_S         0.5       /* with Relay: ask the oncoming lane this long before pulling out */
#define PASS_HOLD_S        1.0       /* an oncoming car's answer holds the pass this long */
#define PASS_SETTLE_S      1.3       /* lane change half done to fully across (3.5 m at 1.5 m/s):
                                        the lidar's lanes are only right once the car is centred */
/* Clear-road rule (driver -R), after the Motor Vehicles (Driving) Regulations 2017, reg. 14:
 * no overtaking unless the traffic situation is clear. Made concrete: the car's own lidar
 * must see the oncoming lane clear for the whole distance the pass needs (pass time times
 * the closing speed with an oncoming car), else it does not pull out. Relay answers can
 * only hold a pass back further; they never stand in for what the lidar cannot see. */
#define PASS_ONCOMING_MS   25.0f     /* oncoming speed assumed when none is known (90 km/h) */
#define PASS_LC_S          2.3       /* one lane change (3.5 m at 1.5 m/s) */
#define PASS_MARGIN_S      1.5       /* spare time when the pass is done */
#define REQ_STOP_DECEL     1.5f      /* a requested (planned) stop: gentle braking */
#define REQ_STOP_DECEL_MAX 4.0f      /* ... firmer only if the stop point is closer than planned */
#define PASS_ROOM_M        6.0f      /* a car behind an overtaker keeps this much more room
                                        behind the car being passed, for it to drop back into */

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
    double resume_since;      /* own-lidar danger gone since (sim time); <0 = not */
    float resume_lead_v;      /* speed of the vehicle ahead when that started (pulling away) */
    float seen_gap;           /* the last lidar gap measured ahead, and whether that thing */
    int seen_still;           /* stood still: an object that stood still in plain view and is
                                 gone has left the road; one that drove off may only be hidden */
    uint32_t resumed;         /* times this car drove on after braking */
    double scan_t;
    /* ChainBreak: stop point from Relay hazard warnings (odometer metres), NAN = none */
    double odo, last_t;
    double stop_at;
    float car_len;
    /* road and other lanes (from the lidar), for escape and the hazard report */
    int lanes, lane, shoulder;        /* shoulder: lane number, -1 = none */
    float lane_dy[CAR_MAX_LANES];     /* sideways offset to each lane, + = left */
    float lane_near[CAR_MAX_LANES];   /* nearest return ahead in each lane, NAN = none */
    float lane_closing[CAR_MAX_LANES];
    uint8_t lanes_stopped;            /* bit n: something standing still ahead in lane n */
    int shoulder_clear;
    uint8_t lanes_blocked;            /* bit n: a Relay warning said lane n is blocked */
    int escape;                       /* steering onto the shoulder */
    int no_escape;                    /* experiment: never take the shoulder */
    double caution_until;             /* sim time; caution on while t < this */
    float speed;
    /* sense check */
    double hazard_odo;                /* where warnings say the hazard is (odometer m), NAN = none */
    int clear_scans;                  /* scans in a row that saw that spot clear */
    double checked_scan_t;
    int withdrawn;                    /* set when a warning was found false (chainbreak clears it) */
    int no_check;                     /* experiment: sense check off */
    /* lanes beside and behind (lidar), for lane changes */
    int8_t same_way[CAR_MAX_LANES];   /* traffic in that lane goes this car's way */
    int side_clear[CAR_MAX_LANES];    /* nothing beside this car in that lane */
    float side_x[CAR_MAX_LANES];      /* nearest return beside/near in that lane (+ ahead), NAN none */
    float rear_near[CAR_MAX_LANES];   /* nearest return behind in that lane, NAN none */
    float rear_closing[CAR_MAX_LANES];
    int lane_target;                  /* lane change under way to this lane, -1 none */
    float speed_bias;                 /* helping another car: cruise this much faster/slower */
    double bias_until;
    /* overtaking (driver -P) */
    float pass_speed;                 /* the speed this driver wants; 0 = never overtakes */
    float lead_v;                     /* speed of the vehicle ahead, from the lidar */
    int pass_lane, pass_home;         /* oncoming lane used to pass, own lane */
    int passing;                      /* 0 no, 1 pulling out and passing, 2 pulling back in */
    int pass_want;                    /* stuck behind slower traffic, wants to pass */
    double slow_since;                /* behind slower traffic since; <0 = not */
    double pass_in_since;             /* reached the oncoming lane at; <0 = not yet */
    float pass_ref_x, pass_lead_v;    /* the car being passed: where the lidar last saw it
                                         (m ahead of this car, at pass_ref_t) and its speed */
    double pass_ref_t;
    int pass_ask;                     /* Relay on: ask the oncoming lane before pulling out */
    double pass_asked_at;             /* first ask for this pass (manoeuvre.c), <0 = none */
    double pass_veto_until;           /* an oncoming car answered: no pass before this */
    double first_pass_t, first_veto_t;
    unsigned passes, pass_aborts;
    int sight_rule;                   /* driver -R: the clear-road rule above */
    float lidar_range;                /* m, from the vehicle update */
    float pass_need_m;                /* clear road the pass needs (last worked out) */
    double held_sight_t, held_rear_t, held_ahead_t;  /* first time a wanted pass was held, and why */
    double behind_passer_until;       /* the car ahead in this lane is overtaking (Relay) */
    double first_room_t;              /* first time this car kept room for an overtaker */
    float onc_dist, onc_speed;        /* nearest oncoming car that answered: estimated
                                         distance (m, from signal strength) and its speed */
    double onc_t;
    /* requests from the car ahead (decide.h): keep a gap, follow as a convoy, stop */
    float req_gap_m;                  /* gap to keep behind the car ahead; NAN = none */
    double req_gap_until;
    float follow_v;                   /* convoy: at most this speed (the requester's) */
    double follow_until;
    double req_stop_odo;              /* planned stop point (odometer m), NAN = none */
    double req_stop_until;
    /* risk advisor (decide.h): 0..1, NAN = not known (advisor off, late or gone) */
    float risk;
    double risk_t;
    int ai;                           /* driver -A: the advisor may make the car more careful */
    float ai_speed;                   /* the advisor's speed limit (m/s) while ai_speed_until */
    double ai_speed_until;
    double first_ai_caution_t;
    unsigned ai_cautions;
    /* potholes reported by Relay */
    double pothole_odo;               /* next reported pothole in this lane (odometer m), NAN = none */
    int pothole_slow;                 /* slowing down or holding speed for it */
};

#define SLOT_SPACING_M   3.0f   /* gap to leave to each stopped car ahead */
#define STOP_MARGIN_M    3.0f
#define CHAINBREAK_MIN_DECEL 2.0f

static inline void driving_init(struct driving *d, float reaction_s) {
    *d = (struct driving){ .reaction_s = reaction_s, .v0 = -1, .gap = NAN, .prev_gap = NAN,
                           .prev_t = -1, .hazard_since = -1, .warned_at = -1, .resume_since = -1, .seen_gap = NAN,
                           .last_t = -1, .stop_at = NAN, .car_len = 4.5f, .shoulder = -1,
                           .caution_until = -1, .hazard_odo = NAN, .lane_target = -1,
                           .pass_lane = -1, .pass_home = -1, .slow_since = -1, .pass_asked_at = -1,
                           .pass_veto_until = -1, .pass_in_since = -1, .pothole_odo = NAN, .first_pass_t = -1, .first_veto_t = -1,
                           .lidar_range = 120.0f, .behind_passer_until = -1, .held_sight_t = -1, .held_rear_t = -1, .held_ahead_t = -1, .first_room_t = -1,
                           .onc_dist = NAN, .onc_speed = NAN, .onc_t = -1,
                           .req_gap_m = NAN, .req_gap_until = -1, .follow_until = -1, .req_stop_odo = NAN,
                           .req_stop_until = -1, .risk = NAN, .risk_t = -1, .first_ai_caution_t = -1, .ai_speed_until = -1 };
    for (int i = 0; i < CAR_MAX_LANES; i++) d->lane_near[i] = d->side_x[i] = d->rear_near[i] = NAN;
}

/* Road layout and this car's lane, from each vehicle update. */
static inline void driving_road(struct driving *d, const struct car_sense *s) {
    d->lanes = s->lanes < CAR_MAX_LANES ? s->lanes : CAR_MAX_LANES;
    d->lane = s->lane;
    d->shoulder = s->shoulder_lane < d->lanes ? s->shoulder_lane : -1;
    for (int i = 0; i < d->lanes; i++) { d->lane_dy[i] = car_lane_offset(s, i); d->same_way[i] = (int8_t)car_lane_same_way(s, i); }
    d->speed = s->speed;
    d->car_len = s->car_length_cm / 100.0f;
}

/* Every lane's nearest return ahead, and the shoulder beside and ahead of the car. */
static inline void driving_scan_lanes(struct driving *d, const struct car_lidar *l, float dt) {
    float near[CAR_MAX_LANES], rear[CAR_MAX_LANES], side[CAR_MAX_LANES];
    int shoulder_hits = 0, side_hits[CAR_MAX_LANES] = { 0 };
    float side_half = d->car_len + SIDE_MARGIN_M;
    for (int i = 0; i < CAR_MAX_LANES; i++) near[i] = rear[i] = side[i] = NAN;
    for (int k = 0; k < l->beams; k++) {
        if (!l->range_cm[k]) continue;
        float a = 2.0f * (float)M_PI * k / l->beams, r = l->range_cm[k] / 100.0f;
        float x = r * cosf(a), y = r * sinf(a);          /* x ahead, y to the left */
        for (int i = 0; i < d->lanes; i++) {
            if (fabsf(y - d->lane_dy[i]) > LANE_HALF_M) continue;
            if (i == d->shoulder && x > -d->car_len - 3.0f && x < LANE_LOOK_M) shoulder_hits++;
            if (i != d->lane && fabsf(x) <= side_half) side_hits[i]++;
            if (x < -side_half && x > -LANE_LOOK_M && (isnan(rear[i]) || -x < rear[i])) rear[i] = -x;
            if (i != d->lane && fabsf(x) < 25.0f && (isnan(side[i]) || fabsf(x) < fabsf(side[i]))) side[i] = x;
            if (i != d->lane && x > 0 && x < LANE_LOOK_M && (isnan(near[i]) || x < near[i])) near[i] = x;
        }
    }
    d->shoulder_clear = d->shoulder >= 0 && d->shoulder != d->lane && shoulder_hits == 0;
    d->lanes_stopped = 0;
    for (int i = 0; i < d->lanes; i++) {
        if (!isnan(near[i]) && !isnan(d->lane_near[i]) && dt > 1e-3f)
            d->lane_closing[i] = (d->lane_near[i] - near[i]) / dt;
        else if (isnan(near[i]))
            d->lane_closing[i] = 0;
        d->lane_near[i] = near[i];
        if (!isnan(rear[i]) && !isnan(d->rear_near[i]) && dt > 1e-3f)
            d->rear_closing[i] = 0.6f * d->rear_closing[i] + 0.4f * (d->rear_near[i] - rear[i]) / dt;
        else if (isnan(rear[i]))
            d->rear_closing[i] = 0;
        d->rear_near[i] = rear[i];
        d->side_clear[i] = side_hits[i] == 0;
        d->side_x[i] = side[i];
        /* standing still: it comes closer at about this car's own speed (an oncoming car
         * comes closer at about twice that, a car going the same way hardly at all) */
        if (!isnan(near[i]) && fabsf(d->lane_closing[i] - d->speed) < 3.0f) d->lanes_stopped |= 1u << i;
    }
}

/* New lidar scan: update the gap to whatever is ahead and how fast it is closing. */
static inline void driving_on_scan(struct driving *d, const struct car_lidar *l, float car_len) {
    double t = l->t_ns / 1e9;
    driving_scan_lanes(d, l, d->scan_t > 0 ? (float)(t - d->scan_t) : 0);
    d->scan_t = t;
    float g = car_lidar_gap(l, 0, car_len);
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
    d->lead_v = d->tracking ? d->speed - d->closing : d->speed;
    d->seen_gap = g; d->seen_still = d->tracking && fabsf(d->lead_v) < SEEN_STILL_MS;
}

/* Is something ahead about to be hit? (from this car's own lidar) */
static inline int driving_hazard(const struct driving *d, float v) {
    if (isnan(d->gap)) return 0;
    float ttc = d->closing > 0.5f ? d->gap / d->closing : INFINITY;
    return ttc < TTC_HAZARD_S || d->gap < 0.3f * v;
}

/* A Relay hazard warning from a car known to be ahead. dist_m: this car's front to the
 * hazard; between: vehicles in between (they will stop first, each needs a slot). */
static inline void driving_warn(struct driving *d, double t, float dist_m, int between, uint8_t lanes_blocked) {
    double stop = d->odo + dist_m - between * (d->car_len + SLOT_SPACING_M) - STOP_MARGIN_M;
    if (isnan(d->stop_at) || stop < d->stop_at) d->stop_at = stop;
    if (isnan(d->hazard_odo) || d->odo + dist_m < d->hazard_odo) d->hazard_odo = d->odo + dist_m;
    if (d->warned_at < 0) d->warned_at = t;
    d->lanes_blocked |= lanes_blocked;
}

/* A hazard blocks this car's lane, but where it is relative to this car is not known
 * (oncoming traffic is not in this car's queue). Slow to a speed this car can stop from
 * within 60% of what its lidar sees, taking its driver's reaction time into account
 * (danger is only recognised once the time to reach it is short, not at full range). */
static inline float driving_safe_speed(const struct driving *d, float lidar_range_m) {
    float dist = 0.6f * lidar_range_m, a = CAUTION_BRAKE, r = d->reaction_s;
    return a * (-r + sqrtf(r * r + 2.0f * dist / a));   /* solves r*v + v^2/(2a) = dist */
}
static inline void driving_caution(struct driving *d, double t, uint8_t lanes_blocked) {
    d->caution_until = t + CAUTION_HOLD_S;
    d->lanes_blocked |= lanes_blocked;
}

/* Every car that warned this car has said all clear (HAZARD_OVER): forget the warnings.
 * Braking it started on its own lidar stays until that danger is over too. */
static inline void driving_all_clear(struct driving *d, double t) {
    if (d->hazard_since < 0) d->braking = 0;
    d->stop_at = NAN; d->hazard_odo = NAN; d->warned_at = -1; d->clear_scans = 0;
    d->lanes_blocked = 0;
    if (d->caution_until > t || d->caution_until == 0) d->caution_until = t;
}

/* Sense check, once per lidar scan: can this car see the spot a warning says is blocked,
 * and is its lane clear there? Ten clear scans in a row: the warning was false. Only
 * while this car's own lidar sees no danger (then it brakes on its own anyway). */
static inline void driving_sense_check(struct driving *d, float lidar_range_m) {
    if (d->no_check || isnan(d->hazard_odo) || d->scan_t == d->checked_scan_t) return;
    if (d->lanes_blocked && !(d->lanes_blocked & (1u << d->lane))) return;  /* not about this lane */
    if (d->escape) return;            /* committed to the shoulder: stay stopped there */
    d->checked_scan_t = d->scan_t;
    float ahead = (float)(d->hazard_odo - d->odo);
    if (ahead < 0) ahead = 0;
    int visible = ahead + CHECK_CLEAR_M < CHECK_VIEW * lidar_range_m;
    int clear = isnan(d->gap) || d->gap > ahead + CHECK_CLEAR_M;
    if (!visible || !clear || d->hazard_since >= 0) { d->clear_scans = 0; return; }
    if (++d->clear_scans < CHECK_SCANS) return;
    d->stop_at = NAN; d->hazard_odo = NAN; d->warned_at = -1; d->braking = 0;
    d->lanes_blocked = 0; d->clear_scans = 0; d->withdrawn = 1;
}

/* Is there room to move into `lane` now, as this car's own lidar sees it? The lane must go
 * this car's way, not be the shoulder or reported blocked, be empty beside this car, have
 * nothing close ahead in it, and nothing coming up behind faster than REAR_SAFE_S allows. */
static inline int driving_gap_clear(const struct driving *d, int lane) {
    if (lane < 0 || lane >= d->lanes || lane == d->lane || !d->same_way[lane] || lane == d->shoulder) return 0;
    if ((d->lanes_blocked & (1u << lane)) || !d->side_clear[lane]) return 0;
    float r = d->rear_near[lane], c = d->rear_closing[lane] > 0 ? d->rear_closing[lane] : 0;
    if (!isnan(r) && r < SIDE_MARGIN_M + REAR_SAFE_S * c) return 0;
    float a = d->lane_near[lane];
    if (!isnan(a) && d->lane_closing[lane] > 0.5f && a / d->lane_closing[lane] < 2.0f * REAR_SAFE_S) return 0;
    return 1;
}

/* This car has arrived in another lane. A warning that only blocked the old lane no longer
 * applies to it (the new lane was not reported blocked, or it would not have moved). */
static inline void driving_lane_changed(struct driving *d) {
    d->lane_target = -1;
    if (d->hazard_since < 0 && !(d->lanes_blocked & (1u << d->lane))) {
        d->stop_at = NAN; d->hazard_odo = NAN; d->warned_at = -1; d->braking = 0;
    }
}

/* Lanes another lane's traffic must not move into: blocked by a warning, or this car's
 * lidar sees something standing still there. */
static inline int driving_no_overtake(const struct driving *d) {
    uint8_t others = (uint8_t)(d->lanes_blocked & ~(1u << d->lane));
    if (d->shoulder >= 0) others &= (uint8_t)~(1u << d->shoulder);
    return (d->warned_at >= 0 || d->caution_until >= 0) && others != 0;
}

/* A pothole reported dist_m ahead of this car's front bumper, in its lane. */
static inline void driving_pothole(struct driving *d, float dist_m) {
    if (dist_m < -d->car_len) return;                         /* already behind this car */
    double at = d->odo + dist_m;
    if (isnan(d->pothole_odo) || at < d->pothole_odo - 5.0 || fabs(at - d->pothole_odo) < 5.0) d->pothole_odo = at;
}

/* Overtaking: the lane beside this car whose traffic comes the other way. */
static inline int driving_pass_lane(const struct driving *d) {
    int best = -1;
    for (int i = 0; i < d->lanes; i++) {
        if (i == d->lane || i == d->shoulder || d->same_way[i] || fabsf(d->lane_dy[i]) > 4.5f) continue;
        if (best < 0 || fabsf(d->lane_dy[i]) < fabsf(d->lane_dy[best])) best = i;
    }
    return best;
}

/* Clear road an overtake needs (m): time to pull out, get past the car ahead with
 * PASS_RETURN_M to spare and pull back in, times the closing speed with an oncoming car
 * (this car at its passing speed plus the faster of the assumed and the reported oncoming
 * speed), plus PASS_MARGIN_S of that closing speed. */
static inline float driving_pass_need(const struct driving *d) {
    float rel = d->pass_speed - d->lead_v;
    if (rel < 1.0f) rel = 1.0f;
    float gap = isnan(d->gap) ? FOLLOW_GAP_M : d->gap;
    float cover = gap + 2.0f * d->car_len + PASS_RETURN_M;
    float onc = !isnan(d->onc_speed) && d->onc_speed > PASS_ONCOMING_MS ? d->onc_speed : PASS_ONCOMING_MS;
    float tp = cover / rel + 2.0f * (float)PASS_LC_S;
    return (tp + (float)PASS_MARGIN_S) * (d->pass_speed + onc);
}

/* Overtaking, once per vehicle update (driver -P). Pull out only when this car's own lidar
 * sees the oncoming lane clear ahead and beside it, and (with Relay) after asking that lane
 * and hearing no oncoming car answer. Messages can only hold a pass back or end it early:
 * an answer that arrives before this car has drawn level with the car it is passing sends
 * it back behind that car. */
static inline void driving_pass(struct driving *d, double t) {
    if (d->pass_speed <= 0) return;
    int slow = !isnan(d->gap) && d->gap < PASS_LOOK_M && d->lead_v > 1.0f &&
               d->lead_v < d->pass_speed - PASS_SLOWER_MS;
    if (d->passing == 0) {
        d->pass_want = 0;
        if (!slow) { d->slow_since = -1; d->pass_asked_at = -1; return; }
        if (d->slow_since < 0) d->slow_since = t;
        int pl = driving_pass_lane(d);
        int calm = !d->braking && !d->escape && d->warned_at < 0 && t >= d->caution_until &&
                   d->hazard_since < 0 && d->lane_target < 0;
        if (pl < 0 || !calm || t - d->slow_since < PASS_AFTER_S || (d->lanes_blocked & (1u << pl))) return;
        if (t < d->behind_passer_until) { if (d->held_ahead_t < 0) d->held_ahead_t = t; return; }    /* the car ahead is overtaking */
        d->pass_want = 1;
        d->pass_lane = pl;
        if (!isnan(d->lane_near[pl]) || !d->side_clear[pl]) return;      /* own lidar: not clear */
        float r = d->rear_near[pl], rc = d->rear_closing[pl] > 0 ? d->rear_closing[pl] : 0;
        if (!isnan(r) && r < SIDE_MARGIN_M + REAR_SAFE_S * rc) { if (d->held_rear_t < 0) d->held_rear_t = t; return; }  /* coming up behind */
        d->pass_need_m = driving_pass_need(d);
        if (d->sight_rule && CHECK_VIEW * d->lidar_range < d->pass_need_m) { if (d->held_sight_t < 0) d->held_sight_t = t; return; }
        if (t < d->pass_veto_until) return;                               /* an oncoming car answered */
        if (d->pass_ask && (d->pass_asked_at < 0 || t - d->pass_asked_at < PASS_ASK_S)) return;
        d->passing = 1; d->pass_want = 0; d->pass_home = d->lane; d->lane_target = pl; d->pass_in_since = -1;
        d->pass_ref_x = d->gap + d->car_len; d->pass_ref_t = t; d->pass_lead_v = d->lead_v;
        if (d->first_pass_t < 0) d->first_pass_t = t;
        return;
    }
    int home = d->pass_home;
    if (d->passing == 1) {
        /* an oncoming car answered while this car is still behind the one it is passing:
         * drop back in behind it */
        int behind = !isnan(d->lane_near[home]) && d->side_clear[home];
        if (t < d->pass_veto_until && behind) {
            d->passing = 2; d->lane_target = home; d->pass_aborts++;
            return;
        }
        /* where the car being passed is: the lidar's latest sighting, carried forward at
         * the speed difference (fog can blank a whole scan; that must not look like "past") */
        if (d->lane == d->pass_lane) {
            float x = !isnan(d->side_x[home]) ? d->side_x[home] : d->lane_near[home];
            if (!isnan(x)) { d->pass_ref_x = x; d->pass_ref_t = t; }
        }
        float est = d->pass_ref_x - (d->speed - d->pass_lead_v) * (float)(t - d->pass_ref_t);
        /* past it: reckoned far enough behind, and the lidar agrees: nothing ahead in the own
         * lane any more, nothing beside, and nothing close behind */
        if (d->lane == d->pass_lane && d->pass_in_since < 0) d->pass_in_since = t;
        if (d->pass_in_since >= 0 && t - d->pass_in_since >= PASS_SETTLE_S &&
            est < -(d->car_len + PASS_RETURN_M) &&
            d->side_clear[home] && isnan(d->lane_near[home]) &&
            (isnan(d->rear_near[home]) || d->rear_near[home] > PASS_RETURN_M)) {
            d->passing = 2; d->lane_target = home; d->passes++;
        }
        return;
    }
    if (d->lane == home) {                                                /* back in */
        d->passing = 0; d->lane_target = -1; d->slow_since = -1; d->pass_asked_at = -1;
    }
}

/* One decision per vehicle update: the acceleration to command (negative = brake).
 * lidar_range_m sets caution's safe speed; when d->escape is set, steer to d->shoulder. */

static inline float driving_decide(struct driving *d, double t, float v, int crashed, float lidar_range_m) {
    if (d->last_t >= 0) d->odo += v * (t - d->last_t);
    d->last_t = t;
    if (crashed) return 0;
    if (d->v0 < 0) d->v0 = d->pass_speed > 0 ? d->pass_speed : v;
    d->lidar_range = lidar_range_m;
    driving_sense_check(d, lidar_range_m);
    driving_pass(d, t);
    int hazard = driving_hazard(d, v);
    if (hazard && d->hazard_since < 0) d->hazard_since = t;
    if (!hazard && !d->braking) d->hazard_since = -1;
    /* the danger this car braked for on its own lidar is over: the vehicle ahead is pulling
     * away again (a queue moving off, a car that braked and drove on), or something that
     * stood still in plain view (well inside the lidar's range) is gone: it left the road.
     * Not "gone" when it was moving: a car that swerved onto the shoulder or drove out of
     * sight in fog may leave a wreck beyond it that the lidar can't see yet. Not while a
     * Relay warning stands: that ends with the sender's all clear (HAZARD_OVER) or the
     * sense check. A vehicle standing still ahead never counts as over. */
    int left_road = isnan(d->gap) && d->seen_still && !isnan(d->seen_gap) &&
                    d->seen_gap < CHECK_VIEW * lidar_range_m;
    int pulling = !isnan(d->gap) && d->tracking && d->lead_v > RESUME_LEAD_MS && d->closing < 0;
    if (pulling && d->resume_since >= 0 && d->lead_v < d->resume_lead_v - 0.3f) pulling = 0;  /* slowing */
    if (d->braking && !d->escape && d->warned_at < 0 && !hazard && (left_road || pulling)) {
        if (d->resume_since < 0) { d->resume_since = t; d->resume_lead_v = d->lead_v; }
        else if (pulling && d->lead_v > d->resume_lead_v) d->resume_lead_v = d->lead_v;
        if (t - d->resume_since >= RESUME_S && (left_road || d->lead_v > d->resume_lead_v - 0.3f)) {
            d->braking = 0; d->hazard_since = -1; d->resume_since = -1; d->resumed++;
        }
    } else d->resume_since = -1;
    int react = d->hazard_since >= 0 && t - d->hazard_since >= d->reaction_s;
    int heard = d->warned_at >= 0 && t - d->warned_at >= REACTION_RELAY_S;
    if (react || heard) d->braking = 1;
    if (d->braking) {
        if (v < 0.05f) return -1.0f;
        /* escape: only for a car Relay has warned (so it knows a queue is stopping ahead).
         * Braking fully cannot stop it before the car ahead: take the shoulder if the
         * lidar shows it clear and no warning says it is blocked. */
        if (!d->escape && !d->no_escape && heard && v > 3.0f && d->shoulder_clear &&
            !(d->lanes_blocked & (1u << d->shoulder))) {
            /* too late for the slot in the queue (the warning came too close) ... */
            float room = isnan(d->stop_at) ? INFINITY : (float)(d->stop_at - d->odo);
            int cannot = room < 0.5f || v * v / (2.0f * room) > MAX_BRAKE + 0.5f;
            /* ... or for the car right ahead, as the lidar sees it now */
            if (!isnan(d->gap) && d->closing > 0) {
                float g = d->gap - 1.0f;
                if (d->closing * d->closing / (2.0f * (g > 0.5f ? g : 0.5f)) > MAX_BRAKE) cannot = 1;
            }
            if (cannot) d->escape = 1;
        }
        if (d->escape) return -MAX_BRAKE;                         /* steering and braking */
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
    float want = d->v0;
    if (t < d->bias_until) want += d->speed_bias;      /* helping another car change lane */
    d->pothole_slow = 0;
    if (!isnan(d->pothole_odo)) {                      /* a pothole reported ahead */
        float ahead = (float)(d->pothole_odo - d->odo);
        if (ahead < -d->car_len) d->pothole_odo = NAN;  /* both axles over it */
        else {
            d->pothole_slow = 1;
            float room = ahead - 2.0f, need = (v * v - POTHOLE_SPEED_MS * POTHOLE_SPEED_MS) /
                                               (2.0f * (room > 0.5f ? room : 0.5f));
            if (v > POTHOLE_SPEED_MS + 0.3f && need > 1.5f)
                return -(need > POTHOLE_DECEL_MAX ? POTHOLE_DECEL_MAX : need);
            if (v <= POTHOLE_SPEED_MS + 0.3f || ahead < 2.0f) want = POTHOLE_SPEED_MS;
            else if (want > v) want = v;               /* don't speed up towards it */
        }
    }
    if (d->pass_speed > 0 && d->passing != 1 && !isnan(d->gap)) {
        float follow = d->lead_v + 0.5f * (d->gap - FOLLOW_GAP_M);   /* stay behind slower traffic */
        if (follow < want) want = follow;
    }
    /* requests from the car ahead, as this car's decision layer accepted them (decide.c):
     * a gap to keep, a convoy speed, a planned stop. Each only lowers what the car wants. */
    if (t < d->req_gap_until && !isnan(d->req_gap_m) && !isnan(d->gap)) {
        float keep = d->lead_v + 0.5f * (d->gap - d->req_gap_m);
        if (keep < want) want = keep;
    }
    if (t < d->follow_until) {
        if (d->follow_v < want) want = d->follow_v;
        if (isnan(d->gap) && want > v) want = v;        /* can't see the car ahead: don't close in */
    }
    if (t < d->req_stop_until && !isnan(d->req_stop_odo)) {
        float room = (float)(d->req_stop_odo - d->odo);
        float vs = room > 0.3f ? sqrtf(2.0f * REQ_STOP_DECEL * room) : 0;   /* gentle stop there */
        if (vs < want) want = vs;
        if (room < 0.5f && v < 0.3f) return -1.0f;      /* stopped at the point: hold */
    }
    int ai_slow = 0;
    if (t < d->ai_speed_until && d->ai_speed < want) {  /* the risk advisor's speed */
        want = d->ai_speed; ai_slow = 1;
    }
    if (t < d->behind_passer_until && !isnan(d->gap)) {    /* the car ahead is overtaking: */
        float room = FOLLOW_GAP_M + d->car_len + PASS_ROOM_M;   /* leave it room to drop back */
        float keep = d->lead_v + 0.5f * (d->gap - room);
        if (keep < want) want = keep;
        if (d->first_room_t < 0) d->first_room_t = t;
    }
    if (t < d->caution_until) {
        float safe = driving_safe_speed(d, lidar_range_m);
        if (safe < want) want = safe;
        if (v > want + 0.5f) return -CAUTION_DECEL;
    }
    float a = CRUISE_GAIN * (want - v);
    int asked = t < d->req_gap_until || t < d->follow_until || t < d->req_stop_until;
    float hi = d->passing == 1 ? PASS_ACCEL : 1,
          lo = d->pass_speed > 0 || t < d->behind_passer_until || asked || ai_slow ? -CAUTION_DECEL : -1;
    if (t < d->req_stop_until && !isnan(d->req_stop_odo)) {       /* follow the stopping curve */
        float room = (float)(d->req_stop_odo - d->odo), need = v * v / (2.0f * (room > 0.5f ? room : 0.5f));
        if (need > -a) a = -need;
        lo = -REQ_STOP_DECEL_MAX;
    }
    return a > hi ? hi : a < lo ? lo : a;
}

#endif
