/* driver: the car's driving program.
 *
 * Reads the car's devices (carlink), finds the vehicle or obstacle ahead in the lidar
 * scan, estimates how fast the gap is closing, and decides brake/throttle on every
 * 100 Hz vehicle update (include/driving.h). Two driver models:
 *   human  reacts 1.2 s after the hazard becomes visible (fog limits this to the lidar
 *          range, the same as a person's view)
 *   aeb    lidar automatic emergency braking, reacts after 0.25 s
 * With -r, ChainBreak runs on top (include/chainbreak.h): warnings to and from other
 * cars through Relay, stopping in the queue, escape to the shoulder, caution.
 *
 * Usage: driver [-m human|aeb] [-r] [-E] [-S] [-p PRIORITY] [-v]
 *   -E  experiment: never escape to the shoulder
 *   -S  experiment: no sense check (believe every signed warning)
 *   -M  experiment: no manoeuvres (never ask other cars for a gap, never change lane)
 *   -N  experiment: naive manoeuvres (change lane as soon as any car ACCEPTs)
 *   -P SPEED  this driver wants to drive at SPEED m/s: follows slower traffic and overtakes
 *       it through the oncoming lane when its own lidar sees that lane clear (with -r it
 *       first asks the oncoming lane through Relay, see manoeuvre.h)
 *   -R  clear-road rule for overtaking: pull out only if the own lidar sees the oncoming
 *       lane clear for the whole distance the pass needs (driving.h, driving_pass_need)
 *   -A  risk advisor on (decide.h): ask the advisor process ten times a second; its risk
 *       may make the car more careful (slow to what it can stop from, bigger gaps)
 *   -Q PLAN  requests to the cars behind (with -r), e.g. "2:follow:20,12:keep:40,18:stop:90":
 *       at 2 s FOLLOW ME at 20 m, at 12 s KEEP DISTANCE 40 m, at 18 s STOP 90 m ahead
 */
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "carlink.h"
#include "chainbreak.h"
#include "driving.h"
#include "decide.h"

int main(int argc, char **argv) {
    const char *model = "human";
    float pass_speed = 0;
    int prio = 30, verbose = 0, use_relay = 0, no_escape = 0, no_check = 0, no_mnv = 0, naive = 0, opt;
    int sight_rule = 0, ai = 0;
    const char *plan = NULL;
    while ((opt = getopt(argc, argv, "m:rESMNRAQ:P:p:v")) != -1) {
        if (opt == 'm') model = optarg;
        else if (opt == 'r') use_relay = 1;
        else if (opt == 'E') no_escape = 1;
        else if (opt == 'S') no_check = 1;
        else if (opt == 'M') no_mnv = 1;
        else if (opt == 'N') naive = 1;
        else if (opt == 'R') sight_rule = 1;
        else if (opt == 'A') ai = 1;
        else if (opt == 'Q') plan = optarg;
        else if (opt == 'P') pass_speed = (float)atof(optarg);
        else if (opt == 'p') prio = atoi(optarg);
        else if (opt == 'v') verbose = 1;
        else { fprintf(stderr, "usage: driver [-m human|aeb] [-r] [-E] [-S] [-M] [-N] [-R] [-A] [-Q PLAN] [-P SPEED] [-p PRIORITY] [-v]\n"); return 1; }
    }
    struct sched_param sp = { .sched_priority = prio };
    if (sched_setscheduler(0, SCHED_FIFO, &sp) == -1) perror("sched_setscheduler");

    int fs = open(CAR_DEV_SENSE, O_RDONLY);
    int fl = open(CAR_DEV_LIDAR, O_RDONLY);
    int fc = open(CAR_DEV_CONTROL, O_WRONLY);
    if (fs == -1 || fl == -1 || fc == -1) { perror("open vehicle devices"); return 1; }

    struct driving d;
    driving_init(&d, strcmp(model, "aeb") == 0 ? REACTION_AEB_S : REACTION_HUMAN_S);
    d.no_escape = no_escape;
    d.no_check = no_check;
    d.pass_speed = pass_speed;
    d.pass_ask = use_relay && pass_speed > 0;
    d.sight_rule = sight_rule;
    struct chainbreak cb;
    if (use_relay && chainbreak_open(&cb) != 0) { perror("chainbreak: relay"); return 1; }
    if (use_relay) { cb.mv.off = no_mnv; cb.mv.naive = naive; }
    /* -Q: with Relay the requests go to the cars behind (manoeuvre.c); this car itself stops
     * where a STOP says, with or without Relay (so runs without Relay stop at the same place) */
    double self_stop_t = -1; float self_stop_m = 0;
    if (plan) {
        if (use_relay && manoeuvre_plan(&cb.mv, plan) != 0) { fprintf(stderr, "driver: bad -Q plan\n"); return 1; }
        const char *st = strstr(plan, ":stop:");
        if (st) {
            const char *b = st; while (b > plan && b[-1] != ',') b--;
            self_stop_t = atof(b); self_stop_m = (float)atof(st + 6);
        }
    }
    d.ai = ai;
    struct advisor_link adv;
    advisor_init(&adv);
    double next_ask = 0;

    struct car_sense s = { 0 };
    static struct car_lidar l;
    uint32_t ticks = 0, last_scan = 0;
    double escaped_at = 0;
    uint64_t worst_ns = 0, sum_ns = 0;
    for (;;) {
        ssize_t n = read(fs, &s, sizeof s);
        if (n == 0) break;                                   /* run over */
        if (n != sizeof s) { if (errno == EINTR) continue; perror("read sense"); break; }
        driving_road(&d, &s);
        if (s.scan_seq != last_scan && read(fl, &l, sizeof l) > 0) {
            driving_on_scan(&d, &l, s.car_length_cm / 100.0f);
            last_scan = l.scan_seq;
        }
        double t = s.t_ns / 1e9;
        if (ai && t >= next_ask) {                           /* the risk advisor, 10 times a second */
            float f[ADVISOR_NIN];
            decide_features(&d, s.speed, s.lidar_max_cm / 100.0f, f);
            float safe_v = -1, r = advisor_ask(&adv, f, t, &safe_v);
            if (r >= 0) decide_risk(&d, t, r, safe_v); else d.risk = NAN;   /* late or gone: rules alone */
            next_ask = t + ADVISOR_PERIOD_S;
        }
        if (self_stop_t >= 0 && t >= self_stop_t) {          /* this car's own planned stop */
            d.req_stop_odo = d.odo + self_stop_m; d.req_stop_until = 1e9; self_stop_t = -1;
        }
        if (use_relay) chainbreak_update(&cb, &d, &s);
        struct car_control c = {
            .accel_cmd = driving_decide(&d, t, s.speed, s.crashed, s.lidar_max_cm / 100.0f),
            .target_lane = (int8_t)(d.escape ? d.shoulder : d.lane_target >= 0 ? d.lane_target : s.lane),
            .flags = (uint8_t)((d.braking || s.broken_down ? CAR_HAZARD_LIGHTS : 0) | (d.escape ? CAR_SWERVE : 0) |
                               (t < d.caution_until && !d.braking ? CAR_CAUTION : 0) |
                               (t < d.ai_speed_until && d.ai_speed < d.v0 - 0.5f && !d.braking ? CAR_ADVISOR : 0) |
                               ((t < d.req_gap_until || t < d.follow_until || t < d.req_stop_until) && !d.braking ? CAR_REQUEST : 0) | (driving_no_overtake(&d) ? CAR_NO_OVERTAKE : 0) |
                               (d.pothole_slow ? CAR_POTHOLE : 0)),
            .sense_seq = s.seq,
        };
        if (d.escape && !escaped_at) escaped_at = t;
        if (write(fc, &c, sizeof c) != sizeof c) break;
        uint64_t took = car_now_ns() - s.rx_mono_ns;        /* update in -> decision out */
        if (took > worst_ns) worst_ns = took;
        sum_ns += took;
        ticks++;
        if (verbose && ticks % 100 == 0)
            printf("t=%.2f v=%.1f gap=%.1f closing=%.1f cmd=%.1f\n",
                   s.t_ns / 1e9, s.speed, d.gap, d.closing, c.accel_cmd);
    }
    if (use_relay) chainbreak_report(&cb);
    if (pass_speed > 0) {
        if (d.first_veto_t >= 0)
            printf("driver: overtaking: an oncoming car answered through Relay at t=%.2f s: waited\n", d.first_veto_t);
        if (d.first_pass_t >= 0)
            printf("driver: overtaking: pulled out into the oncoming lane at t=%.2f s (own lidar saw it clear); "
                   "passed %u, dropped back %u\n", d.first_pass_t, d.passes, d.pass_aborts);
        else printf("driver: overtaking: never pulled out\n");
        if (d.held_sight_t >= 0)
            printf("driver: overtaking: clear-road rule: the pass needs %.0f m of clear road, the lidar sees %.0f m: "
                   "did not pull out (first at t=%.2f s)\n", d.pass_need_m, CHECK_VIEW * d.lidar_range, d.held_sight_t);
        if (d.held_rear_t >= 0) printf("driver: overtaking: held at t=%.2f s: a vehicle coming up behind in that lane\n", d.held_rear_t);
        if (d.held_ahead_t >= 0) printf("driver: overtaking: held at t=%.2f s: the car ahead was overtaking (Relay)\n", d.held_ahead_t);
    }
    if (d.first_room_t >= 0) printf("driver: kept room behind the car being overtaken from t=%.2f s\n", d.first_room_t);
    if (ai) {
        advisor_report(&adv);
        if (d.first_ai_caution_t >= 0)
            printf("decide: risk advisor called for caution from t=%.2f s (%u answers): held to its speed\n",
                   d.first_ai_caution_t, d.ai_cautions);
        else printf("decide: risk advisor never called for caution\n");
    }
    if (escaped_at) printf("driver: could not stop in time: steered onto the hard shoulder at t=%.2f s\n", escaped_at);
    if (d.resumed) printf("driver: the danger it braked for was over (the vehicle ahead pulled away, or what stood "
                          "in the lane left it): drove on %u times\n", d.resumed);
    printf("driver (%s%s): %u decisions, update-to-decision mean %.1f us, worst %.1f us, %s\n",
           model, use_relay ? " + chainbreak" : "", ticks, ticks ? sum_ns / 1e3 / ticks : 0.0, worst_ns / 1e3,
           s.crashed ? "CRASHED" : s.broken_down ? "broken down, not hit" : "no crash");
    return 0;
}
