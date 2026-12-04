/* guard: keep a service running. If it dies abnormally it is started again at once.
 * The service runs without core dumps (RLIMIT_CORE 0): while QNX's dumper writes a core
 * file, the dead service still holds its clients; with no dump it is gone at once.
 *
 * Usage: guard PROGRAM [ARGS...]
 */
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: guard PROGRAM [ARGS...]\n"); return 1; }
    struct rlimit nocore = { 0, 0 };
    setrlimit(RLIMIT_CORE, &nocore);               /* inherited by the service */
    setvbuf(stdout, NULL, _IOLBF, 0);
    for (unsigned restarts = 0;; restarts++) {
        pid_t pid;
        if (posix_spawn(&pid, argv[1], NULL, NULL, &argv[1], environ) != 0) { perror("guard: spawn"); return 1; }
        int status;
        while (waitpid(pid, &status, 0) == -1) { }
        if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return 0;   /* finished normally */
        printf("guard: %s died (%s %d), restarting\n", argv[1], WIFSIGNALED(status) ? "signal" : "exit",
               WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
        if (restarts > 20) { printf("guard: too many restarts, giving up\n"); return 1; }
    }
}
