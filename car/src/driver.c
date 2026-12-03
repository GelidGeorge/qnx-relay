/* driver: the car's driving program.
 *
 * Reads the car's devices (carlink), finds the vehicle or obstacle ahead in the lidar
 * scan, estimates how fast the gap is closing, and decides brake/throttle on every
 * 100 Hz vehicle update (include/driving.h). Two driver models:
 *   human  reacts 1.2 s after the hazard becomes visible (fog limits this to the lidar
 *          range, the same as a person's view)
 *   aeb    lidar automatic emergency braking, reacts after 0.25 s
 * With -r, ChainBreak runs on top (include/chainbreak.h): warnings to and from other
 * cars through Relay.
 *
 * Usage: driver [-m human|aeb] [-r] [-p PRIORITY] [-v]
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
    struct chainbreak cb;
    if (use_relay && chainbreak_open(&cb) != 0) { perror("chainbreak: relay"); return 1; }

    struct car_sense s = { 0 };
    static struct car_lidar l;
    uint32_t ticks = 0, last_scan = 0;
    uint64_t worst_ns = 0, sum_ns = 0;
    for (;;) {
        ssize_t n = read(fs, &s, sizeof s);
        if (n == 0) break;                                   /* run over */
        if (n != sizeof s) { if (errno == EINTR) continue; perror("read sense"); break; }
        if (s.scan_seq != last_scan && read(fl, &l, sizeof l) > 0) {
            driving_on_scan(&d, &l, s.car_length_cm / 100.0f);
            last_scan = l.scan_seq;
        }
        if (use_relay) chainbreak_update(&cb, &d, &s);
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
    if (use_relay) chainbreak_report(&cb);
    printf("driver (%s%s): %u decisions, update-to-decision mean %.1f us, worst %.1f us, %s\n",
           model, use_relay ? " + chainbreak" : "", ticks, ticks ? sum_ns / 1e3 / ticks : 0.0, worst_ns / 1e3,
           s.crashed ? "CRASHED" : "no crash");
    return 0;
}
