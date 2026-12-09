/* 1 kHz periodic loop: how late does each wakeup arrive? (timing check for a new virtual machine setup) */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <sched.h>
#include <pthread.h>
#include <sys/neutrino.h>

#define N 3000
static long PERIOD_NS = 1000000L;

static long ns(const struct timespec *t) { return t->tv_sec * 1000000000L + t->tv_nsec; }

int main(void)
{
    if (getenv("TICK_US")) {
        struct _clockperiod cp = { .nsec = atol(getenv("TICK_US")) * 1000, .fract = 0 };
        ClockPeriod(CLOCK_REALTIME, &cp, NULL, 0);
    }
    if (getenv("PERIOD_US")) PERIOD_NS = atol(getenv("PERIOD_US")) * 1000;
    struct sched_param sp = { .sched_priority = 50 };
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    static long late[N];
    struct timespec next, now;
    clock_gettime(CLOCK_MONOTONIC, &next);
    for (int i = 0; i < N; i++) {
        next.tv_nsec += PERIOD_NS;
        if (next.tv_nsec >= 1000000000L) { next.tv_nsec -= 1000000000L; next.tv_sec++; }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
        clock_gettime(CLOCK_MONOTONIC, &now);
        late[i] = ns(&now) - ns(&next);
    }
    long max = 0, sum = 0, over = 0, jmax = 0;
    for (int i = 1; i < N; i++) {
        long j = labs(late[i] - late[i - 1]);   /* interval deviation from the period */
        if (j > jmax) jmax = j;
    }
    for (int i = 0; i < N; i++) {
        sum += late[i];
        if (late[i] > max) max = late[i];
        if (late[i] > PERIOD_NS / 2) over++;
    }
    printf("period=%ld us  ", PERIOD_NS / 1000);
    printf("wakeups=%d  mean_late=%ld us  max_late=%ld us  late>half_period=%ld  max_period_jitter=%ld us\n",
           N, sum / N / 1000, max / 1000, over, jmax / 1000);
    return 0;
}
