/* relay_bench: measures Relay itself, as a messaging platform. An ordinary app on librelay.
 *
 * One car pings; every other car answers. For every answer the pinging car records:
 *   - round trip, app to app, on its own clock (CLOCK_MONOTONIC): send, through relayd and the
 *     radio and every car that passed it on, to the other car's app, and the answer back
 *   - hops each way, and the time the message spent inside cars (relayd's age_us, summed
 *     per hop: QNX time only, no radio)
 *   - where the answering car's Relay placed the pinging car (ahead/behind, metres, cars in
 *     between: lidar gaps, no GPS) and the simulator time then, to compare with the truth
 *     (tools/bench_report.py reads world.jsonl)
 *   - which pings got no answer from which car (delivery)
 *   - Relay's own share, each on one car's clock: radio in -> app (deliver_us), and the
 *     answer's relay_send call (send_us; for SAFETY the frame is on the radio when it returns)
 *
 *   relay_bench -i CAR -e [-u safety|normal|bulk] [-H HOPS]           answer pings (every car)
 *   relay_bench -i CAR -p [-u ...] [-H HOPS] [-n COUNT] [-t PERIOD_MS] [-s START_S] [-b BYTES]
 *
 * -u: the urgency both ways. SAFETY needs the QNX ability relay/safety (run as root) and uses
 *     the test types RELAY_T_TEST_PING/PONG (relay_types.h); NORMAL and BULK use this app's
 *     own maker-defined types, as a car maker's app would.
 * One line per answer: "pong seq=.. car=.. rtt_us=.. ..."; a summary at the end of the run.
 * Exits when the run ends (/dev/vehicle/sense reads 0 bytes).
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "carlink.h"
#include "relay_api.h"

#define T_PING_MAKER  0x8F10u        /* maker RELAY_MAKER_TEST */
#define T_PONG_MAKER  0x8F11u
#define MAX_PINGS     4096
#define MAX_CARS      32

struct __attribute__((packed)) bench_msg {
    uint32_t seq;
    uint16_t from_car, to_car;       /* to_car 0: every car answers */
    uint64_t t0_ns;                  /* pinging car's CLOCK_MONOTONIC when it sent the ping */
    /* filled in by the answering car, about the ping it received */
    uint8_t  ping_hops, where, cars_between, urg;
    uint32_t dist_dm;
    uint32_t ping_age_us;
    uint64_t sim_ns;                 /* simulator time when the ping arrived there */
    uint32_t deliver_us;             /* there: its radio received the ping -> this app had it (one clock) */
    uint32_t send_us;                /* there: how long relay_send of this answer took */
};

static volatile sig_atomic_t stop;
static volatile uint64_t sim_ns;     /* latest vehicle update's simulator time */
static uint32_t last_send_us;        /* echo: how long the previous answer's relay_send took */
static void on_term(int sig) { stop = 1; }

/* the run's clock and its end: the car's vehicle updates */
static void *sense_thread(void *arg) {
    int fd = open(CAR_DEV_SENSE, O_RDONLY);
    if (fd == -1) { perror("relay_bench: " CAR_DEV_SENSE); stop = 1; return NULL; }
    struct car_sense s;
    for (;;) {
        ssize_t n = read(fd, &s, sizeof s);
        if (n == sizeof s) { sim_ns = s.t_ns; continue; }
        if (n == -1 && errno == EINTR) continue;
        break;                                       /* 0 bytes: the run is over */
    }
    stop = 1;
    return NULL;
}

static int cmp_u32(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

int main(int argc, char **argv) {
    int car = 0, echo = 0, ping = 0, urg = RELAY_NORMAL, hops = 8, count = 100, period_ms = 200, bytes = 0;
    double start_s = 3.0;
    int opt;
    while ((opt = getopt(argc, argv, "i:epu:H:n:t:s:b:")) != -1) {
        if (opt == 'i') car = atoi(optarg);
        else if (opt == 'e') echo = 1;
        else if (opt == 'p') ping = 1;
        else if (opt == 'u') urg = !strcmp(optarg, "safety") ? RELAY_SAFETY : !strcmp(optarg, "bulk") ? RELAY_BULK : RELAY_NORMAL;
        else if (opt == 'H') hops = atoi(optarg);
        else if (opt == 'n') count = atoi(optarg);
        else if (opt == 't') period_ms = atoi(optarg);
        else if (opt == 's') start_s = atof(optarg);
        else if (opt == 'b') bytes = atoi(optarg);
        else { fprintf(stderr, "usage: relay_bench -i CAR (-e | -p) [-u safety|normal|bulk] [-H HOPS] [-n COUNT] [-t PERIOD_MS] [-s START_S] [-b BYTES]\n"); return 1; }
    }
    if (!car || echo == ping) { fprintf(stderr, "relay_bench: give -i CAR and one of -e, -p\n"); return 1; }
    if (count > MAX_PINGS) count = MAX_PINGS;
    if (bytes < (int)sizeof(struct bench_msg)) bytes = sizeof(struct bench_msg);
    if (bytes > RELAY_MAX_PAYLOAD) bytes = RELAY_MAX_PAYLOAD;
    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGTERM, on_term);

    uint16_t t_ping = urg == RELAY_SAFETY ? RELAY_T_TEST_PING : T_PING_MAKER;
    uint16_t t_pong = urg == RELAY_SAFETY ? RELAY_T_TEST_PONG : T_PONG_MAKER;
    uint16_t maker = urg == RELAY_SAFETY ? RELAY_MAKER_NONE : RELAY_MAKER_TEST;
    static const char *uname[] = { "safety", "normal", "bulk" };

    relay_t *r = relay_open();
    if (!r) { perror("relay_bench: relay_open"); return 1; }
    relay_subscribe(r, echo ? t_ping : t_pong, echo ? t_ping : t_pong);
    pthread_t th;
    pthread_create(&th, NULL, sense_thread, NULL);

    static uint8_t buf[RELAY_MAX_PAYLOAD];
    struct relay_msg m;
    struct bench_msg b;

    if (echo) {
        unsigned answered = 0, refused = 0;
        while (!stop) {
            ssize_t got = relay_recv(r, &m, 50);
            uint64_t t_got = car_now_ns();
            if (got < (ssize_t)sizeof b) { if (got < 0 && errno != ETIMEDOUT) usleep(20000); continue; }
            memcpy(&b, m.payload, sizeof b);
            if (b.to_car && b.to_car != car) continue;
            b.to_car = (uint16_t)car;                /* the answer says who answers */
            b.ping_hops = m.in.env.hops; b.where = m.in.where; b.cars_between = m.in.cars_between;
            b.dist_dm = m.in.dist_dm; b.ping_age_us = m.in.env.age_us; b.sim_ns = sim_ns;
            b.send_us = last_send_us;
            b.urg = (uint8_t)urg;
            b.deliver_us = (uint32_t)((t_got - m.in.rx_mono_ns) / 1000);
            memset(buf, 0, sizeof buf);
            uint64_t ts = car_now_ns();
            memcpy(buf, &b, sizeof b);
            int ok = relay_send(r, t_pong, maker, urg, hops, buf, (size_t)got) == 0;
            b.send_us = (uint32_t)((car_now_ns() - ts) / 1000);
            /* the time the send took goes out with the next answer: patch it in for the record */
            last_send_us = b.send_us;
            if (ok) answered++; else refused++;
        }
        printf("relay_bench: car %d answered %u pings (%s), refused by Relay %u; reconnects %u\n",
               car, answered, uname[urg], refused, relay_reconnects(r));
        return 0;
    }

    /* the pinging car */
    static uint32_t rtt[MAX_PINGS * MAX_CARS];
    static uint8_t got_ans[MAX_PINGS][MAX_CARS];
    static uint32_t rtt_car[MAX_CARS][MAX_PINGS];
    unsigned nrtt = 0, n_car[MAX_CARS] = { 0 }, hops_car[MAX_CARS] = { 0 };
    uint64_t start = car_now_ns() + (uint64_t)(start_s * 1e9), next = start;
    int sent = 0, refused = 0;
    printf("relay_bench: car %d pings %d times every %d ms from %.1f s, %s, %d bytes, hop limit %d\n",
           car, count, period_ms, start_s, uname[urg], bytes, hops);
    while (!stop) {
        uint64_t now = car_now_ns();
        if (sent < count && now >= next) {
            b = (struct bench_msg){ .seq = (uint32_t)sent, .from_car = (uint16_t)car, .to_car = 0, .t0_ns = car_now_ns() };
            memset(buf, 0, sizeof buf);
            memcpy(buf, &b, sizeof b);
            if (relay_send(r, t_ping, maker, urg, hops, buf, (size_t)bytes) != 0) refused++;
            sent++;
            next += (uint64_t)period_ms * 1000000u;
        }
        int wait = sent < count ? (int)((next > now ? next - now : 0) / 1000000u) : 50;
        ssize_t got = relay_recv(r, &m, wait < 1 ? 1 : wait);
        uint64_t t1 = car_now_ns();
        if (got < (ssize_t)sizeof b) { if (got < 0 && errno != ETIMEDOUT) usleep(20000); continue; }
        memcpy(&b, m.payload, sizeof b);
        if (b.from_car != car || b.seq >= (uint32_t)sent || b.to_car >= MAX_CARS) continue;
        if (got_ans[b.seq][b.to_car]) continue;     /* a second copy of the same answer */
        got_ans[b.seq][b.to_car] = 1;
        uint32_t us = (uint32_t)((t1 - b.t0_ns) / 1000);
        rtt[nrtt++] = us;
        rtt_car[b.to_car][n_car[b.to_car]++] = us;
        hops_car[b.to_car] = b.ping_hops;
        printf("pong seq=%u car=%u rtt_us=%u hops_out=%u hops_back=%u age_out_us=%u age_back_us=%u "
               "where=%u dist_dm=%d cars=%u sim_ms=%llu deliver_there_us=%u deliver_here_us=%u send_there_us=%u\n",
               b.seq, b.to_car, us, b.ping_hops, m.in.env.hops, b.ping_age_us, m.in.env.age_us, b.where,
               b.dist_dm == RELAY_DIST_NONE ? -1 : (int)b.dist_dm, b.cars_between,
               (unsigned long long)(b.sim_ns / 1000000u), b.deliver_us, (uint32_t)((t1 - m.in.rx_mono_ns) / 1000), b.send_us);
    }
    /* summary: per answering car, then all */
    printf("relay_bench: car %d sent %d pings (%s, %d bytes), refused by Relay %d\n", car, sent, uname[urg], bytes, refused);
    for (int c = 1; c < MAX_CARS; c++) {
        if (c == car) continue;
        unsigned n = n_car[c];
        if (!n) continue;
        qsort(rtt_car[c], n, sizeof(uint32_t), cmp_u32);
        printf("relay_bench: car %2d: %u of %d answered (%.1f%%), %u hops out, round trip median %.2f ms, worst %.2f ms\n",
               c, n, sent, 100.0 * n / (sent ? sent : 1), hops_car[c], rtt_car[c][n / 2] / 1e3, rtt_car[c][n - 1] / 1e3);
    }
    if (nrtt) {
        qsort(rtt, nrtt, sizeof(uint32_t), cmp_u32);
        printf("relay_bench: all answers %u: round trip median %.2f ms, 99%% %.2f ms, worst %.2f ms; reconnects %u\n",
               nrtt, rtt[nrtt / 2] / 1e3, rtt[nrtt * 99 / 100] / 1e3, rtt[nrtt - 1] / 1e3, relay_reconnects(r));
    }
    return 0;
}
