/* driver: the baseline car, without Relay.
 *
 * Reads the car's devices (carlink), finds the vehicle or obstacle ahead in the lidar
 * scan, estimates how fast the gap is closing, and decides brake/throttle every 100 Hz
 * vehicle update. Two models:
 *   human  the driver reacts 1.2 s after the hazard becomes visible (fog limits this
 *          to the lidar range, the same as a person's view)
 *   aeb    lidar automatic emergency braking, reacts after 0.25 s
 * Same logic as sim/stub_car.py, which exists only for host-side tuning.
 *
 * With -r, ChainBreak is on (first cut, on top of Relay /dev/relay):
 *   - when this car's own lidar sees a hazard (or it has crashed), it broadcasts a
 *     SAFETY hazard message every 200 ms, relayed car to car;
 *   - when a hazard message arrives from a car Relay knows is AHEAD, the car brakes
 *     automatically, aiming to stop at its own slot in the queue.
 *
 * Usage: driver [-m human|aeb] [-r] [-p PRIORITY] [-v]
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "carlink.h"
#include "driving.h"
#include "relay_api.h"

int main(int argc, char **argv) {
    const char *model = "human";
    int prio = 30, verbose = 0, use_relay = 0, opt;
    while ((opt = getopt(argc, argv, "m:rp:v")) != -1) {
        if (opt == 'm') model = optarg;
        else if (opt == 'r') use_relay = 1;
        else if (opt == 'p') prio = atoi(optarg);
        else if (opt == 'v') verbose = 1;
        else { fprintf(stderr, "usage: driver [-m human|aeb] [-r] [-p PRIORITY] [-v]\n"); return 1; }
    }
    struct sched_param sp = { .sched_priority = prio };
    if (sched_setscheduler(0, SCHED_FIFO, &sp) == -1) perror("sched_setscheduler");

    int fs = open(CAR_DEV_SENSE, O_RDONLY);
    int fl = open(CAR_DEV_LIDAR, O_RDONLY);
    int fc = open(CAR_DEV_CONTROL, O_WRONLY);
    if (fs == -1 || fl == -1 || fc == -1) { perror("open vehicle devices"); return 1; }

    struct driving d;
    driving_init(&d, strcmp(model, "aeb") == 0 ? REACTION_AEB_S : REACTION_HUMAN_S);

    relay_t *rl = NULL;
    if (use_relay) {
        rl = relay_open();
        if (!rl) { perror("relay_open"); return 1; }
        relay_subscribe(rl, RELAY_T_HAZARD, RELAY_T_HAZARD);
    }
    struct relay_msg rin;
    uint64_t send_worst_ns = 0, first_send_ns = 0;
    double first_hazard_t = -1;
    double last_tx = -1;
    uint32_t sent = 0, heard = 0, heard_unknown = 0;
    double first_t = -1; unsigned first_hops = 0; float first_dist = NAN; unsigned first_between = 0;
    uint64_t first_age_us = 0; float first_rx_latency_us = 0;

    struct car_sense s;
    static struct car_lidar l;
    uint32_t ticks = 0, last_scan = 0;
    uint64_t worst_ns = 0, sum_ns = 0;
    for (;;) {
        ssize_t n = read(fs, &s, sizeof s);
        if (n == 0) break;                                   /* run over */
        if (n != sizeof s) { if (errno == EINTR) continue; perror("read sense"); break; }
        if (s.scan_seq != last_scan) {
            if (read(fl, &l, sizeof l) > 0) {
                driving_on_scan(&d, &l, s.car_length_cm / 100.0f);
                last_scan = l.scan_seq;
            }
        }
        if (rl) {
            double t = s.t_ns / 1e9;
            d.car_len = s.car_length_cm / 100.0f;
            /* warnings from other cars */
            while (relay_recv(rl, &rin, 0) >= (ssize_t)sizeof(struct relay_hazard)) {
                struct relay_hazard hz;
                memcpy(&hz, rin.payload, sizeof hz);
                if (rin.in.where != RELAY_WHERE_AHEAD) { heard_unknown++; continue; }
                heard++;
                float dist = rin.in.dist_dm / 10.0f + hz.gap_dm / 10.0f;
                /* unknown count: assume a packed queue (safe: brakes harder, never later) */
                int between = rin.in.cars_between != RELAY_COUNT_NONE ? rin.in.cars_between
                            : (int)(rin.in.dist_dm / 10.0f / (d.car_len + SLOT_SPACING_M));
                if (hz.gap_dm > 0) between++;       /* the warning car itself also stops before the hazard */
                if (first_t < 0) {
                    first_t = t; first_hops = rin.in.env.hops; first_dist = dist; first_between = between;
                    first_age_us = rin.in.env.age_us;
                    first_rx_latency_us = (car_now_ns() - rin.in.rx_mono_ns) / 1e3f;
                }
                if (!s.crashed) driving_warn(&d, t, dist, between);
            }
            /* this car's own hazard: warn the cars behind */
            if ((d.hazard_since >= 0 || s.crashed) && t - last_tx >= 0.2) {
                int kind = s.crashed ? HAZARD_COLLISION
                         : (d.closing > 0.8f * s.speed ? HAZARD_STOPPED_OBJECT : HAZARD_HARD_BRAKING);
                uint64_t t0 = car_now_ns();
                if (first_hazard_t < 0) first_hazard_t = t;
                if (relay_send_hazard(rl, kind, s.crashed || isnan(d.gap) ? 0 : d.gap, d.closing, s.speed) == 0) sent++;
                uint64_t took = car_now_ns() - t0;          /* how long the send call blocked */
                if (took > send_worst_ns) send_worst_ns = took;
                if (sent == 1) first_send_ns = took;
                last_tx = t;
            }
        }
        struct car_control c = {
            .accel_cmd = driving_decide(&d, s.t_ns / 1e9, s.speed, s.crashed),
            .target_lane = (int8_t)s.lane,
            .flags = d.braking ? CAR_HAZARD_LIGHTS : 0,
            .sense_seq = s.seq,
        };
        if (write(fc, &c, sizeof c) != sizeof c) break;
        uint64_t took = car_now_ns() - s.rx_mono_ns;        /* update in -> decision out */
        if (took > worst_ns) worst_ns = took;
        sum_ns += took;
        ticks++;
        if (verbose && ticks % 100 == 0)
            printf("t=%.2f v=%.1f gap=%.1f closing=%.1f cmd=%.1f\n",
                   s.t_ns / 1e9, s.speed, d.gap, d.closing, c.accel_cmd);
    }
    if (rl) {
        struct relay_stats rs;
        relay_get_stats(rl, &rs);
        if (first_hazard_t >= 0)
            printf("chainbreak: own lidar saw danger at t=%.3f s; sending the warning took %.0f us "
                   "(worst send %.0f us)\n", first_hazard_t, first_send_ns / 1e3, send_worst_ns / 1e3);
        if (first_t >= 0)
            printf("chainbreak: first warning at t=%.3f s, %u hops, hazard %.1f m ahead, %u cars between, "
                   "%.0f us inside cars on the way, picked up %.0f us after radio arrival\n",
                   first_t, first_hops, first_dist, first_between, (double)first_age_us, first_rx_latency_us);
        printf("chainbreak: hazard messages sent %u, heard from cars ahead %u, not known to be ahead %u; "
               "relayd: rx %u dup %u relayed %u, safety send worst %u us, relay worst %u us, beacons %u\n",
               sent, heard, heard_unknown, rs.rx, rs.dup, rs.relayed, rs.safety_tx_worst_us,
               rs.relay_worst_us, rs.tx[RELAY_NORMAL]);
        printf("chainbreak: relayd mode 0x%x, bad signatures dropped %u, library reconnects %u\n",
               rs.mode, rs.bad_sig, relay_reconnects(rl));
    }
    printf("driver (%s%s): %u decisions, update-to-decision mean %.1f us, worst %.1f us, %s\n",
           model, use_relay ? " + chainbreak" : "", ticks, ticks ? sum_ns / 1e3 / ticks : 0.0, worst_ns / 1e3,
           s.crashed ? "CRASHED" : "no crash");
    return 0;
}
