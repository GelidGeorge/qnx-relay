/* ask: ask the cars behind you to do something, over Relay, and read their answers.
 *
 *   ask keep|stop|follow METRES [-w WAIT_S] [-t FOR_S] [-v SPEED_MS] [-l LANE]
 *
 *   keep 40     "keep at least 40 m behind the car ahead of you"
 *   stop 80     "I'll stop 80 m ahead of my front bumper: stop behind me"
 *   follow 20   "follow me as a convoy, 20 m apart, at SPEED_MS at most"
 *
 * Waits WAIT_S seconds (default 2), asks for FOR_S seconds (default 10), then ends the
 * request with DONE. Every second it prints every car's latest answer, nearest first.
 * Each car decides for itself (car/src/decide.c in this project): the request can only make
 * it more careful, and no answer is never a yes.
 *
 * Runs as root: requests are SAFETY messages, which need the QNX ability "relay/safety".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "relay_api.h"

static double now_s(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static const char *answer(const struct relay_reply *y, char *buf, size_t n) {
    static const char *why[] = { "?", "no room ahead", "traffic behind", "braking", "not safe now",
                                 "oncoming", "too fast to stop in what it sees", "risk advisor says no" };
    if (y->op == MNV_ACCEPT && y->what == MNV_ACT_KEEPING)
        snprintf(buf, n, "ACCEPT  keeping %.1f m", y->arg / 10.0);
    else if (y->op == MNV_ACCEPT && y->what == MNV_ACT_STOPPING)
        snprintf(buf, n, "ACCEPT  stopping, %.1f m to its stop point", y->arg / 10.0);
    else if (y->op == MNV_ACCEPT)
        snprintf(buf, n, "ACCEPT  (%u)", y->what);
    else
        snprintf(buf, n, "REJECT  %s", y->what < 8 ? why[y->what] : "?");
    return buf;
}

static void report(const struct relay_request *q, double t) {
    int yes, no;
    relay_request_count(q, &yes, &no);
    printf("t=%5.1f s  sent %u  answers from %d cars: %d accept, %d reject\n", t, q->sends, q->n, yes, no);
    int order[RELAY_REQ_REPLIES];                 /* nearest first; unknown distance last */
    for (int i = 0; i < q->n; i++) order[i] = i;
    for (int i = 1; i < q->n; i++)
        for (int j = i; j > 0 && q->r[order[j]].dist_dm < q->r[order[j - 1]].dist_dm; j--) {
            int k = order[j]; order[j] = order[j - 1]; order[j - 1] = k;
        }
    for (int i = 0; i < q->n; i++) {
        const struct relay_reply *y = &q->r[order[i]];
        char where[48], what[64];
        if (y->where == RELAY_WHERE_BEHIND && y->dist_dm != RELAY_DIST_NONE)
            snprintf(where, sizeof where, "%5.1f m behind, %u between", y->dist_dm / 10.0, y->cars_between);
        else
            snprintf(where, sizeof where, "position unknown");
        printf("    car %08x  %-26s %s  (%u answers)\n", y->origin, where, answer(y, what, sizeof what), y->answers);
    }
    fflush(stdout);
}

int main(int argc, char **argv) {
    double wait_s = 2, for_s = 10;
    float speed = 0;
    int lane = 0, c;
    while ((c = getopt(argc, argv, "w:t:v:l:")) != -1) {
        if (c == 'w') wait_s = atof(optarg);
        else if (c == 't') for_s = atof(optarg);
        else if (c == 'v') speed = atof(optarg);
        else if (c == 'l') lane = atoi(optarg);
        else return 2;
    }
    if (argc - optind != 2) {
        fprintf(stderr, "usage: ask keep|stop|follow METRES [-w WAIT_S] [-t FOR_S] [-v SPEED_MS] [-l LANE]\n");
        return 2;
    }
    const char *k = argv[optind];
    uint8_t what = !strcmp(k, "keep") ? MNV_KEEP_GAP : !strcmp(k, "stop") ? MNV_STOP :
                   !strcmp(k, "follow") ? MNV_FOLLOW : 0;
    if (!what) { fprintf(stderr, "ask: keep, stop or follow\n"); return 2; }
    uint16_t arg = (uint16_t)(atof(argv[optind + 1]) * 10);       /* decimetres on the air */
    if (what == MNV_FOLLOW && speed <= 0) {      /* the cars would follow at 0 m/s: stop */
        fprintf(stderr, "ask: follow needs -v SPEED_MS, the speed to follow at\n");
        return 2;
    }

    relay_t *r = relay_open();
    if (!r) { perror("ask: relay_open (is relayd running?)"); return 1; }
    relay_subscribe(r, RELAY_T_MANOEUVRE, RELAY_T_MANOEUVRE);      /* answers only */

    double t0 = now_s();
    usleep((useconds_t)(wait_s * 1e6));
    struct relay_request q = { 0 };
    double period = what == MNV_STOP ? 0.2 : 1.0, next_send = 0, next_print = 0;
    printf("asking: %s %.1f m\n", k, arg / 10.0);
    for (;;) {
        double t = now_s() - t0;
        if (t >= wait_s + for_s) break;
        if (t >= next_send) {
            if (relay_request_send(r, &q, what, lane, lane, arg, speed) != 0) perror("ask: send");
            next_send = t + period;
        }
        if (t >= next_print) { report(&q, t); next_print = t + 1.0; }
        double until = next_send < next_print ? next_send : next_print;
        int ms = (int)((until - t) * 1000) + 1;
        struct relay_msg m;
        while (relay_recv(r, &m, ms) > 0) {            /* QNX kernel timeout: no polling */
            relay_request_take(&q, &m);
            ms = 0;
        }
    }
    relay_request_done(r, &q, speed);
    report(&q, now_s() - t0);
    printf("done: sent DONE, the cars go back to their own driving\n");
    relay_close(r);
    return 0;
}
