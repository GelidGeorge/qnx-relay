/* maker_a: an example car-maker app built on Relay (librelay).
 *
 * "Maker A" shares road-grip reports between its cars: every 500 ms it broadcasts this
 * car's grip estimate (MAKERA_T_ROAD_SURFACE, NORMAL urgency, up to 2 hops) and prints
 * reports from other Maker A cars together with where they are (cars ahead, metres) -
 * which Relay works out without GPS. Relay carries the payload without reading it.
 *
 * It can also behave like a heavy real-world app, to test that it can never delay safety:
 *   -b BURST_MS:PERIOD_MS  a worker thread does BURST ms of CPU work every PERIOD ms
 *                          ("decompressing map tiles"), at priority -p (default 20:
 *                          below the driver's 30, above relayd's idle base priority 10)
 *   -t N                   also send N bulk map-tile messages (900 bytes) every 100 ms
 *
 * Usage: maker_a [-b BURST_MS:PERIOD_MS] [-p PRIORITY] [-t N] [-v]
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "carlink.h"
#include "relay_api.h"

static int burst_ms, period_ms, busy_prio = 20;
static volatile sig_atomic_t stop;
static void on_term(int sig) { stop = 1; }
static volatile unsigned long bursts;

static void spin_ms(int ms) {
    uint64_t end = car_now_ns() + (uint64_t)ms * 1000000u;
    volatile uint32_t x = 1;
    while (car_now_ns() < end) for (int i = 0; i < 1000; i++) x = x * 1664525u + 1013904223u;
}

static void *busy_thread(void *arg) {
    for (;;) {
        spin_ms(burst_ms);              /* "decompress a map tile" */
        bursts++;
        usleep((useconds_t)(period_ms - burst_ms) * 1000);
    }
    return NULL;
}

int main(int argc, char **argv) {
    int tiles = 0, verbose = 0, opt;
    while ((opt = getopt(argc, argv, "b:p:t:v")) != -1) {
        if (opt == 'b') sscanf(optarg, "%d:%d", &burst_ms, &period_ms);
        else if (opt == 'p') busy_prio = atoi(optarg);
        else if (opt == 't') tiles = atoi(optarg);
        else if (opt == 'v') verbose = 1;
        else { fprintf(stderr, "usage: maker_a [-b BURST_MS:PERIOD_MS] [-p PRIORITY] [-t N] [-v]\n"); return 1; }
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGTERM, on_term);
    struct sched_param sp = { .sched_priority = 12 };
    sched_setscheduler(0, SCHED_RR, &sp);

    relay_t *r = relay_open();
    if (!r) { perror("maker_a: relay_open"); return 1; }
    relay_subscribe(r, MAKERA_T_ROAD_SURFACE, MAKERA_T_ROAD_SURFACE);
    /* a car maker's app is not a safety app: Relay refuses its safety messages */
    if (relay_send_hazard(r, &(struct relay_hazard){ .kind = HAZARD_HARD_BRAKING, .severity = SEVERITY_CAUTION }) == -1 && errno == EPERM)
        printf("maker_a: running as user %d; Relay refused its safety message (EPERM), as it should\n", (int)geteuid());
    else
        printf("maker_a: running as user %d; WARNING: Relay accepted a safety message from this app\n", (int)geteuid());
    int fs = open(CAR_DEV_SENSE, O_RDONLY | O_NONBLOCK);     /* apps may read vehicle data too */

    if (burst_ms > 0 && period_ms > burst_ms) {
        pthread_attr_t ta;
        pthread_attr_init(&ta);
        pthread_attr_setinheritsched(&ta, PTHREAD_EXPLICIT_SCHED);
        pthread_attr_setschedpolicy(&ta, SCHED_FIFO);
        struct sched_param bp = { .sched_priority = busy_prio };
        pthread_attr_setschedparam(&ta, &bp);
        pthread_t t;
        pthread_create(&t, &ta, busy_thread, NULL);
        pthread_setname_np(t, "maker_a-busy");
        printf("maker_a: busy %d ms of every %d ms at priority %d\n", burst_ms, period_ms, busy_prio);
    }

    static uint8_t tile[900];
    unsigned sent = 0, tiles_sent = 0, tiles_refused = 0, heard = 0, heard_ahead = 0, seq = 0;
    float speed = 0;
    uint64_t next_report = 0, next_tiles = 0;
    struct relay_msg m;
    while (!stop) {
        uint64_t now = car_now_ns();
        struct car_sense s;
        ssize_t n;
        while (fs != -1 && (n = read(fs, &s, sizeof s)) == sizeof s) speed = s.speed;
        if (fs != -1 && (n == 0 || (n == -1 && errno != EAGAIN && errno != EINTR)))
            break;                                           /* run over: the car is switched off */
        if (now >= next_report) {
            struct makera_road rep = { .grip_pct = 55, .surface = 1 /* wet */,
                                       .speed_cms = (uint16_t)(speed * 100), .seq = ++seq };
            if (relay_send(r, MAKERA_T_ROAD_SURFACE, RELAY_MAKER_A, RELAY_NORMAL, 2, &rep, sizeof rep) == 0) sent++;
            next_report = now + 500000000ull;
        }
        if (tiles && now >= next_tiles) {
            for (int i = 0; i < tiles; i++) {
                if (relay_send(r, MAKERA_T_MAP_TILE, RELAY_MAKER_A, RELAY_BULK, 0, tile, sizeof tile) == 0) tiles_sent++;
                else tiles_refused++;                        /* Relay's bulk queue is full: back off */
            }
            next_tiles = now + 100000000ull;
        }
        ssize_t got = relay_recv(r, &m, 20);
        if (got < 0 && errno != ETIMEDOUT) { usleep(20000); continue; }   /* Relay restarting: never spin */
        if (got >= (ssize_t)sizeof(struct makera_road) && m.in.env.maker == RELAY_MAKER_A) {
            heard++;
            if (m.in.where == RELAY_WHERE_AHEAD) heard_ahead++;
            if (verbose) {
                struct makera_road rep;
                memcpy(&rep, m.payload, sizeof rep);
                printf("maker_a: road report grip %u%% from %s %.1f m (%u cars between), %u hops\n",
                       rep.grip_pct, m.in.where == RELAY_WHERE_AHEAD ? "ahead" : "behind/unknown",
                       relay_msg_dist_m(&m), m.in.cars_between, m.in.env.hops);
            }
        }
    }
    printf("maker_a: road reports sent %u, heard %u (%u from cars ahead, with distance); "
           "map tiles sent %u, refused by Relay %u; busy bursts %lu; reconnects %u\n",
           sent, heard, heard_ahead, tiles_sent, tiles_refused, bursts, relay_reconnects(r));
    return 0;
}
