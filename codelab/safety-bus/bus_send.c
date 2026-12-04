/* bus_send: send messages to /dev/bus and measure how long each write() takes.
 *
 * If busd dies and comes back (step 5), it reopens /dev/bus and carries on, and reports
 * how long it was without the service.
 *
 * Usage: bus_send [-u] [-p PRIORITY] [-n COUNT] [-i INTERVAL_MS] [TEXT]
 *   -u  urgent (the message starts with '!': needs the ability "bus/urgent")
 */
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>

#include "bus.h"

static double now_us(void) {
    return (double)ClockCycles() * 1e6 / (double)SYSPAGE_ENTRY(qtime)->cycles_per_sec;
}

int main(int argc, char **argv) {
    int urgent = 0, prio = 30, count = 200, interval_ms = 10, opt;
    while ((opt = getopt(argc, argv, "up:n:i:")) != -1) {
        if (opt == 'u') urgent = 1;
        else if (opt == 'p') prio = atoi(optarg);
        else if (opt == 'n') count = atoi(optarg);
        else if (opt == 'i') interval_ms = atoi(optarg);
        else { fprintf(stderr, "usage: bus_send [-u] [-p PRIORITY] [-n COUNT] [-i INTERVAL_MS] [TEXT]\n"); return 1; }
    }
    const char *what = optind < argc ? argv[optind] : "brake light on";
    char text[BUS_MSG_MAX];
    snprintf(text, sizeof text, "%s%s", urgent ? "!" : "", what);

    struct sched_param sp = { .sched_priority = prio };
    if (sched_setscheduler(0, SCHED_FIFO, &sp) == -1) { perror("bus_send: priority"); return 1; }

    int fd = open(BUS_PATH, O_WRONLY);
    if (fd == -1) { perror("bus_send: " BUS_PATH); return 1; }
    double sum = 0, worst = 0, gap_start = 0, longest_gap = 0;
    int sent = 0, failed = 0, reconnects = 0;
    for (int i = 0; i < count; i++) {
        double t0 = now_us();
        if (write(fd, text, strlen(text)) == (ssize_t)strlen(text)) {
            double dt = now_us() - t0;
            sum += dt; if (dt > worst) worst = dt;
            sent++;
            if (gap_start) {                               /* the service is back */
                double gap = (now_us() - gap_start) / 1e3;
                if (gap > longest_gap) longest_gap = gap;
                printf("bus_send: busd back after %.1f ms\n", gap);
                gap_start = 0;
            }
        } else if (errno == EPERM) {
            printf("bus_send: refused (%s): this program lacks the ability \"%s\"\n", strerror(errno), BUS_ABILITY);
            return 1;
        } else {                                           /* the server is gone: reopen */
            failed++;
            if (!gap_start) { gap_start = t0; printf("bus_send: busd gone (%s)\n", strerror(errno)); }
            close(fd);
            fd = open(BUS_PATH, O_WRONLY);                 /* -1 until busd is back */
            if (fd != -1) reconnects++;
        }
        usleep((useconds_t)interval_ms * 1000);
    }
    printf("bus_send: %d %smessages at priority %d: write() mean %.0f us, worst %.0f us",
           sent, urgent ? "urgent " : "", prio, sent ? sum / sent : 0, worst);
    if (failed) printf("; %d failed while busd was gone, reopened %d times, longest gap %.1f ms", failed, reconnects, longest_gap);
    printf("\n");
    return 0;
}
