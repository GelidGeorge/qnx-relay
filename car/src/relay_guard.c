/* relay_guard: keeps relayd running. If relayd dies abnormally (crash, kill), it is
 * started again at once; apps using librelay reconnect by themselves on their next call.
 * A normal exit (status 0: the run is over) ends the guard too.
 *
 * If relayd keeps dying straight after starting (for example its devices are gone), the
 * guard waits longer between attempts (10 ms doubling to 1 s) instead of restarting in a
 * tight loop: at its high priority, a tight loop would starve everything else on the car.
 * relayd runs without core dumps, so a crash ends it at once (see main).
 * SIGTERM stops relayd and the guard.
 *
 * Usage: relay_guard RELAYD_PATH [relayd options...]
 */
#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

#define QUICK_DEATH_MS  1000.0    /* died sooner than this after starting: back off */
#define BACKOFF_MAX_MS  1000

static volatile sig_atomic_t stop;
static void on_term(int sig) { stop = 1; }

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: relay_guard RELAYD_PATH [options...]\n"); return 1; }
    struct sched_param sp = { .sched_priority = 40 };       /* restart promptly even when busy */
    sched_setscheduler(0, SCHED_FIFO, &sp);
    setvbuf(stdout, NULL, _IOLBF, 0);
    struct sigaction sa = { .sa_handler = on_term };
    sigaction(SIGTERM, &sa, NULL);
    /* No core dump for relayd: while QNX's dumper writes one (8 MB, ~300 ms), the crashed
     * relayd is frozen but not gone, so an app's next call waits for it instead of failing at
     * once and reconnecting to the restarted one. For a safety service, a fast restart beats
     * a post-mortem (production: dumper -b to log just a backtrace). */
    struct rlimit nocore = { 0, 0 };
    setrlimit(RLIMIT_CORE, &nocore);
    unsigned restarts = 0, quick = 0;
    while (!stop) {
        pid_t pid;
        double started = now_ms();
        if (posix_spawn(&pid, argv[1], NULL, NULL, &argv[1], environ) != 0) {
            perror("relay_guard: spawn"); sleep(1); continue;
        }
        int status;
        while (waitpid(pid, &status, 0) == -1) {
            if (errno != EINTR) { perror("relay_guard: waitpid"); return 1; }
            if (stop) kill(pid, SIGTERM);                    /* asked to stop: take relayd along */
        }
        if (stop) break;
        double died = now_ms();
        if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
            printf("relay_guard: relayd finished normally; restarts during run: %u\n", restarts);
            return 0;
        }
        restarts++;
        quick = died - started < QUICK_DEATH_MS ? quick + 1 : 0;
        unsigned wait_ms = 0;
        if (quick) {
            wait_ms = 10u << (quick < 7 ? quick - 1 : 6);
            if (wait_ms > BACKOFF_MAX_MS) wait_ms = BACKOFF_MAX_MS;
        }
        printf("relay_guard: relayd died (%s %d), restarting (restart %u, %s)\n",
               WIFSIGNALED(status) ? "signal" : "exit status",
               WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status), restarts,
               wait_ms ? "it died right after starting: waiting first" : "at once");
        if (wait_ms) usleep(wait_ms * 1000u);
    }
    printf("relay_guard: stopped; restarts during run: %u\n", restarts);
    return 0;
}
