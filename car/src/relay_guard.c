/* relay_guard: keeps relayd running. If relayd dies abnormally (crash, kill), it is
 * started again at once; apps using librelay reconnect by themselves on their next call.
 * A normal exit (status 0: the run is over) ends the guard too.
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
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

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
    unsigned restarts = 0;
    for (;;) {
        pid_t pid;
        if (posix_spawn(&pid, argv[1], NULL, NULL, &argv[1], environ) != 0) {
            perror("relay_guard: spawn"); sleep(1); continue;
        }
        int status;
        while (waitpid(pid, &status, 0) == -1 && errno == EINTR) {}
        double died = now_ms();
        if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
            printf("relay_guard: relayd finished normally; restarts during run: %u\n", restarts);
            return 0;
        }
        restarts++;
        printf("relay_guard: relayd died (%s %d), restarting (restart %u, %.2f ms after death)\n",
               WIFSIGNALED(status) ? "signal" : "exit status",
               WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status), restarts, now_ms() - died);
    }
}
