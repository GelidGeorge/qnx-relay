/* noisy: a busy, badly behaved app. Burns BUSY ms of CPU every EVERY ms, at the priority
 * it asks for (or the highest the kernel allows it), for SECONDS.
 *
 * Usage: noisy [-p PRIORITY] [-b BUSY_MS] [-e EVERY_MS] [-t SECONDS]
 *   defaults: priority 20, busy 90 of every 100 ms, 10 s
 */
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

int main(int argc, char **argv) {
    int want = 20, busy = 90, every = 100, opt;
    double secs = 10;
    while ((opt = getopt(argc, argv, "p:b:e:t:")) != -1) {
        if (opt == 'p') want = atoi(optarg);
        else if (opt == 'b') busy = atoi(optarg);
        else if (opt == 'e') every = atoi(optarg);
        else if (opt == 't') secs = atof(optarg);
        else { fprintf(stderr, "usage: noisy [-p PRIORITY] [-b BUSY_MS] [-e EVERY_MS] [-t SECONDS]\n"); return 1; }
    }
    int got = -1;                                   /* the highest priority the kernel allows */
    for (int p = want; p >= 1 && got < 0; p--) {
        struct sched_param sp = { .sched_priority = p };
        if (sched_setscheduler(0, SCHED_FIFO, &sp) == 0) got = p;
    }
    printf("noisy: asked for priority %d, got %d; busy %d of every %d ms for %.0f s\n", want, got, busy, every, secs);
    fflush(stdout);
    double end = now_ms() + secs * 1e3;
    while (now_ms() < end) {
        double t = now_ms();
        while (now_ms() - t < busy) { }
        usleep((useconds_t)(every - busy) * 1000);
    }
    return 0;
}
