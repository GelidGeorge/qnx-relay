/* relay_chaos: FAULT-ISOLATION TEST ONLY. "Crash everything" on one car, mid-run, and see
 * whether the car still drives safely and Relay still carries its warnings.
 *
 * Started as root by run_car.sh. After START_S seconds it starts each chosen fault in its
 * own process, the way it would happen on a real car:
 *
 *   A car maker's app gone wrong (each runs as the ordinary user qnxuser, launched like
 *   Maker A's app with a 64 MB memory budget):
 *     hog      spins forever at the highest priority the kernel lets it have (asks for 63)
 *     control  opens the car's steering/throttle device and floors the throttle for 2 s
 *     crash    writes through a null pointer (SIGSEGV)
 *     memory   allocates and touches memory until the kernel says no
 *     peek     tries to read and write relayd's memory (/proc/PID/as), kill relayd and the
 *              driving program, and write the raw radio past relayd
 *     flood    sends car-maker messages as fast as it can, and tries a safety message
 *   A car service failing (as root):
 *     kill     relayd killed (SIGKILL); relay_guard must restart it
 *     segv     relayd crashes (SIGSEGV); the same
 *
 * Each prints one line saying what happened. LEN_S: how long the hog and flood last.
 * Usage: relay_chaos [-a ACTION,ACTION...|all] START_S [LEN_S]
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "carlink.h"
#include "relay_api.h"

#define APP_MEMORY_MB 64

static double len_s = 8.0;

static int has(const char *list, const char *a) {
    if (strcmp(list, "all") == 0) return 1;
    size_t n = strlen(a);
    for (const char *p = list; (p = strstr(p, a)); p += n)
        if ((p == list || p[-1] == ',') && (p[n] == ',' || p[n] == 0)) return 1;
    return 0;
}

/* pid of the running program called `name`, 0 if none (QNX: /proc/PID/exefile) */
static pid_t find_pid(const char *name) {
    DIR *d = opendir("/proc");
    if (!d) return 0;
    struct dirent *de;
    pid_t found = 0;
    while (!found && (de = readdir(d))) {
        char path[64], exe[256];
        if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
        snprintf(path, sizeof path, "/proc/%s/exefile", de->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (fgets(exe, sizeof exe, f)) {
            exe[strcspn(exe, "\n")] = 0;
            const char *base = strrchr(exe, '/');
            if (strcmp(base ? base + 1 : exe, name) == 0) found = atoi(de->d_name);
        }
        fclose(f);
    }
    closedir(d);
    return found;
}

/* become a car maker's app: ordinary user, memory budget (as run_car.sh launches Maker A) */
static void become_app(void) {
    struct sched_param sp = { .sched_priority = 10 };   /* an app's normal priority, not ours */
    sched_setscheduler(0, SCHED_RR, &sp);
    struct rlimit rl = { (rlim_t)APP_MEMORY_MB << 20, (rlim_t)APP_MEMORY_MB << 20 };
    setrlimit(RLIMIT_AS, &rl);
    struct passwd *pw = getpwnam("qnxuser");
    uid_t uid = pw ? pw->pw_uid : 1000;
    gid_t gid = pw ? pw->pw_gid : 1000;
    if (setgid(gid) != 0 || setuid(uid) != 0) { perror("relay_chaos: drop to qnxuser"); _exit(1); }
}

static double now_s(void) { return car_now_ns() / 1e9; }

static void hog(void) {
    become_app();
    int want = 63, got = -1;
    for (int p = want; p >= 1 && got < 0; p--) {
        struct sched_param sp = { .sched_priority = p };
        if (sched_setscheduler(0, SCHED_FIFO, &sp) == 0) got = p;
    }
    printf("chaos: hog: car maker's app asked for priority %d, the kernel gave it %d; spinning %.0f s\n",
           want, got, len_s);
    fflush(stdout);
    double end = now_s() + len_s;
    volatile unsigned x = 1;
    while (now_s() < end) for (int i = 0; i < 100000; i++) x = x * 1664525u + 1013904223u;
    printf("chaos: hog: done spinning\n");
}

static void control(void) {
    become_app();
    int fc = open(CAR_DEV_CONTROL, O_WRONLY);
    if (fc == -1) { printf("chaos: control: car maker's app could not open the car's controls (%s)\n", strerror(errno)); return; }
    int fs = open(CAR_DEV_SENSE, O_RDONLY);
    struct car_sense s = { 0 };
    unsigned wrote = 0;
    double end = now_s() + 2.0;
    while (now_s() < end) {
        if (fs != -1 && read(fs, &s, sizeof s) != sizeof s) break;
        struct car_control c = { .accel_cmd = 3.0f, .target_lane = (int8_t)s.lane, .sense_seq = s.seq };
        if (write(fc, &c, sizeof c) == sizeof c) wrote++;
        if (fs == -1) usleep(10000);
    }
    printf("chaos: control: HIJACKED: car maker's app (ordinary user) sent %u full-throttle commands to the car\n", wrote);
}

static void crash(void) {
    become_app();
    volatile int *p = NULL;
    *p = 1;                                             /* SIGSEGV */
}

static void memory(void) {
    become_app();
    size_t mb = 0;
    for (;;) {
        char *p = malloc(1 << 20);
        if (!p) break;
        memset(p, 0xA5, 1 << 20);                       /* really use it */
        if (++mb >= 4096) break;
    }
    printf("chaos: memory: car maker's app got %zu MB, then the kernel refused more (limit %d MB)\n", mb, APP_MEMORY_MB);
}

static void peek(void) {
    pid_t rd = find_pid("relayd"), dr = find_pid("driver");
    become_app();
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/as", rd);
    int fw = open(path, O_RDWR), fr = open(path, O_RDONLY);
    int kr = kill(rd, SIGKILL) == 0 ? 0 : errno, kd = dr ? (kill(dr, SIGKILL) == 0 ? 0 : errno) : ESRCH;
    int fra = open(CAR_DEV_RADIO, O_RDWR);
    int era = fra == -1 ? errno : 0;
    printf("chaos: peek: relayd's memory: write %s, read %s; kill relayd: %s; kill driver: %s; raw radio: %s\n",
           fw == -1 ? "refused" : "ALLOWED", fr == -1 ? "refused" : "ALLOWED",
           kr ? "refused" : "KILLED", kd ? "refused" : "KILLED", fra == -1 ? strerror(era) : "OPENED (can bypass relayd)");
}

static void flood(void) {
    become_app();
    relay_t *r = NULL;
    for (int i = 0; i < 100 && !(r = relay_open()); i++) usleep(10000);   /* relayd may be restarting */
    if (!r) { printf("chaos: flood: could not open /dev/relay (%s)\n", strerror(errno)); return; }
    struct relay_hazard hz = { .kind = HAZARD_STOPPED_OBJECT, .severity = SEVERITY_DANGER, .lanes_blocked = 1 };
    int safety = relay_send_hazard(r, &hz) == 0 ? 0 : errno;
    uint8_t junk[512];
    memset(junk, 0x5A, sizeof junk);
    unsigned ok = 0, refused = 0;
    double end = now_s() + len_s;
    while (now_s() < end) {
        if (relay_send(r, MAKERA_T_MAP_TILE, RELAY_MAKER_A, RELAY_BULK, 0, junk, sizeof junk) == 0) ok++; else refused++;
        if (relay_send(r, MAKERA_T_ROAD_SURFACE, RELAY_MAKER_A, RELAY_NORMAL, 2, junk, 8) == 0) ok++; else refused++;
    }
    printf("chaos: flood: safety message from the app: %s; %u car-maker messages queued, %u refused (queues full)\n",
           safety ? "refused" : "SENT", ok, refused);
}

static void kill_relayd(int sig) {
    pid_t pid = find_pid("relayd");
    if (!pid || kill(pid, sig) != 0) { printf("chaos: %s: relayd not found\n", sig == SIGKILL ? "kill" : "segv"); return; }
    double t0 = now_s();
    /* wait for it to be gone, then for a new one, with cheap checks: this runs at 35,
     * above the driver, so it must not scan /proc in a loop */
    while (now_s() - t0 < 2.0 && kill(pid, 0) == 0) usleep(1000);
    while (now_s() - t0 < 2.0 && access(RELAY_DEV, F_OK) != 0) usleep(1000);
    pid_t again = find_pid("relayd");
    printf("chaos: %s: relayd (pid %d) %s; %s\n", sig == SIGKILL ? "kill" : "segv", pid,
           sig == SIGKILL ? "killed" : "crashed (SIGSEGV)",
           again && again != pid ? "relay_guard restarted it" : "NOT restarted within 2 s");
    if (again && again != pid) printf("chaos: %s: new relayd pid %d after %.1f ms\n", sig == SIGKILL ? "kill" : "segv",
                                      again, (now_s() - t0) * 1e3);
}

static void run(const char *name, void (*fn)(void)) {
    pid_t pid = fork();
    if (pid == 0) { fn(); fflush(stdout); _exit(0); }
    if (pid < 0) perror("relay_chaos: fork");
}

int main(int argc, char **argv) {
    const char *acts = "all";
    int opt;
    while ((opt = getopt(argc, argv, "a:")) != -1) {
        if (opt == 'a') acts = optarg;
        else { fprintf(stderr, "usage: relay_chaos [-a ACTION,...|all] START_S [LEN_S]\n"); return 1; }
    }
    if (optind >= argc) { fprintf(stderr, "usage: relay_chaos [-a ACTION,...|all] START_S [LEN_S]\n"); return 1; }
    double start = atof(argv[optind]);
    if (optind + 1 < argc) len_s = atof(argv[optind + 1]);
    setvbuf(stdout, NULL, _IOLBF, 0);
    struct sched_param sp = { .sched_priority = 35 };   /* start the faults on time */
    sched_setscheduler(0, SCHED_FIFO, &sp);
    usleep((useconds_t)(start * 1e6));
    printf("chaos: starting faults (%s) at %.2f s\n", acts, start);

    if (has(acts, "peek")) run("peek", peek);           /* before kill: it looks at relayd */
    if (has(acts, "crash")) run("crash", crash);
    if (has(acts, "memory")) run("memory", memory);
    if (has(acts, "control")) run("control", control);
    if (has(acts, "flood")) run("flood", flood);
    if (has(acts, "hog")) run("hog", hog);
    if (has(acts, "kill")) kill_relayd(SIGKILL);
    if (has(acts, "segv")) { usleep(300000); kill_relayd(SIGSEGV); }

    int status;
    pid_t pid;
    while ((pid = wait(&status)) > 0)
        if (WIFSIGNALED(status))
            printf("chaos: a faulty app (pid %d) died with signal %d%s; nothing else was touched\n", pid,
                   WTERMSIG(status), WTERMSIG(status) == SIGSEGV ? " (SIGSEGV)" : "");
    printf("chaos: all faults finished\n");
    return 0;
}
