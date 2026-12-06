/* convoy: a private group of cars on Relay: who is where (radar), and orders only they read.
 *
 *   convoy -c CODE -n NAME [-o T:TEXT]... [-t SECS] [-q]
 *   convoy -T                       self-test of the private-group library (no Relay needed)
 *   convoy -g                       print a new random code
 *
 * Every car started with the same CODE joins the same group (relay_group.h). Each prints
 * its radar every 2 s: the other members, nearest first, with Relay's position for each
 * (ahead or behind, distance, cars in between; from lidar, not GPS) and its speed.
 * -o T:TEXT   at T seconds into the run, send the group this order (up to 4; write spaces
 *             as _). Every member that reads it acknowledges, privately; the sender lists
 *             who did.
 * A car with a different code (or none) passes the group's messages on like any others, and
 * its report shows what it could make of them: how many it saw, and how many it could open.
 * Runs as an ordinary user: private messages are NORMAL urgency, never safety.
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "carlink.h"
#include "relay_group.h"

#define GM_ORDER (RELAY_GM_APP + 0)      /* text */
#define GM_ACK   (RELAY_GM_APP + 1)      /* uint32 order number + the acknowledging car's name */

static volatile sig_atomic_t stop;
static void on_term(int sig) { (void)sig; stop = 1; }
static double mono_s(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void print_radar(const relay_group_t *g, const char *me, double t, double now) {
    struct relay_group_member row[RELAY_GROUP_MAX];
    int n = relay_group_radar(g, now, row);
    printf("convoy %s: t=%.0f s radar, %d member%s\n", me, t, n, n == 1 ? "" : "s");
    for (int i = 0; i < n; i++) {
        char where[48];
        if (row[i].where != RELAY_WHERE_UNKNOWN && row[i].dist_dm != RELAY_DIST_NONE)
            snprintf(where, sizeof where, "%5.1f m %s, %u between", row[i].dist_dm / 10.0,
                     row[i].where == RELAY_WHERE_AHEAD ? "ahead " : "behind", row[i].cars_between);
        else
            snprintf(where, sizeof where, "in radio range, place unknown");
        printf("convoy %s:     %-12s %-30s %3.0f km/h  lane %u  heard %.1f s ago\n", me, row[i].name, where,
               row[i].speed_cms * 0.036, row[i].lane, row[i].age_s);
    }
}

/* ---- self-test: three members and an outsider on a wire we control ---- */
struct bus { uint8_t f[64][700]; size_t n[64]; int from[64]; int count; };
struct end { struct bus *b; int id; };
static int bus_tx(void *ctx, const void *frame, size_t len) {
    struct end *e = ctx;
    if (e->b->count == 64 || len > 700) return -1;
    memcpy(e->b->f[e->b->count], frame, len); e->b->n[e->b->count] = len; e->b->from[e->b->count++] = e->id;
    return 0;
}
static int got_kind, got_len; static char got[600];
static void pump(struct bus *b, relay_group_t **g, int ng, double now, uint8_t *keep, size_t *keep_n) {
    for (int round = 0; round < 8 && b->count; round++) {
        struct bus cur = *b;
        b->count = 0;
        for (int i = 0; i < cur.count; i++) {
            if (keep && cur.f[i][0] == 3 && cur.from[i] == 0) { memcpy(keep, cur.f[i], cur.n[i]); *keep_n = cur.n[i]; }
            for (int k = 0; k < ng; k++) {
                if (k == cur.from[i]) continue;
                uint16_t kind; size_t len; int from;
                if (relay_group_take_frame(g[k], cur.f[i], cur.n[i], NULL, now, &kind, got, &len, &from) == 2 && k == 1) {
                    got_kind = kind; got_len = (int)len;
                }
            }
        }
    }
}
static int check(const char *what, int ok) { printf("  %-74s %s\n", what, ok ? "ok" : "FAILED"); return !ok; }

static int selftest(void) {
    struct bus b = { .count = 0 };
    struct end e[4] = { { &b, 0 }, { &b, 1 }, { &b, 2 }, { &b, 3 } };
    char code[20];
    relay_group_make_code(code);
    relay_group_t *g[4] = { relay_group_open_with(bus_tx, &e[0], code, "lead"),
                            relay_group_open_with(bus_tx, &e[1], code, "second"),
                            relay_group_open_with(bus_tx, &e[2], "WRONG-CODE-0000-0000", "outsider"), NULL };
    struct relay_group_stats st;
    struct relay_group_member row[RELAY_GROUP_MAX];
    uint8_t frame[700]; size_t fn = 0;
    int bad = 0;
    printf("convoy self-test (code %s)\n", code);
    for (double t = 0; t < 1.6; t += 0.5) {
        for (int k = 0; k < 3; k++) relay_group_tick(g[k], t, 10, 0, 0);
        pump(&b, g, 3, t, NULL, NULL);
    }
    bad += check("two cars with the same code find each other", relay_group_radar(g[0], 2, row) == 1 && relay_group_radar(g[1], 2, row) == 1);
    relay_group_send(g[0], GM_ORDER, "next exit", 9);
    pump(&b, g, 3, 2, frame, &fn);
    bad += check("a private message arrives, decrypted, at the other member", got_kind == GM_ORDER && got_len == 9 && !memcmp(got, "next exit", 9));
    relay_group_get_stats(g[2], &st);
    bad += check("a car with another code opens nothing (and joins nobody)", st.opened == 0 && st.seen > 0 && st.bad_hello > 0 && relay_group_radar(g[2], 2, row) == 0);
    bad += check("the message on the air doesn't contain its text", fn > 0 && !memmem(frame, fn, "next exit", 9));

    got_kind = 0;
    relay_group_get_stats(g[1], &st); uint32_t rep0 = st.replays, not0 = st.not_ours;
    uint16_t kind; size_t len; int from;
    int r = relay_group_take_frame(g[1], frame, fn, NULL, 3, &kind, got, &len, &from);
    relay_group_get_stats(g[1], &st);
    bad += check("the same message replayed is dropped", r == 1 && st.replays == rep0 + 1);
    frame[fn - 20] ^= 1;
    r = relay_group_take_frame(g[1], frame, fn, NULL, 3, &kind, got, &len, &from);
    relay_group_get_stats(g[1], &st);
    bad += check("a message changed by one bit is dropped", r == 1 && st.not_ours == not0 + 1);

    relay_group_send(g[0], GM_ORDER, "first", 5);
    relay_group_send(g[0], GM_ORDER, "then", 4);
    int r2 = relay_group_take_frame(g[1], b.f[1], b.n[1], NULL, 3, &kind, got, &len, &from);
    int r1 = relay_group_take_frame(g[1], b.f[0], b.n[0], NULL, 3, &kind, got, &len, &from);
    int r1again = relay_group_take_frame(g[1], b.f[0], b.n[0], NULL, 3, &kind, got, &len, &from);
    b.count = 0;
    bad += check("two messages that overtake each other both arrive, each once", r2 == 2 && r1 == 2 && r1again == 1);

    relay_group_send(g[0], GM_ORDER, "one", 3);
    relay_group_send(g[0], GM_ORDER, "one", 3);
    uint8_t a[64], c[64]; size_t an = b.n[0], cn = b.n[1];
    memcpy(a, b.f[0], an); memcpy(c, b.f[1], cn);
    bad += check("the same text sent twice looks different on the air", an == cn && memcmp(a + 9, c + 9, an - 9) != 0);
    pump(&b, g, 3, 3, NULL, NULL);

    g[3] = relay_group_open_with(bus_tx, &e[3], code, "late");            /* a third member, later */
    for (double t = 4; t < 9; t += 0.5) {
        for (int k = 0; k < 4; k++) relay_group_tick(g[k], t, 10, 0, 0);
        pump(&b, g, 4, t, NULL, NULL);
    }
    bad += check("a car that joins later is found by every member", relay_group_radar(g[3], 9, row) == 2 && relay_group_radar(g[0], 9, row) == 2);
    relay_group_seal(g[0]); relay_group_seal(g[1]); relay_group_seal(g[3]);
    relay_group_get_stats(g[0], &st); uint32_t h0 = st.hellos_tx;
    for (double t = 9; t < 14; t += 0.5) {
        for (int k = 0; k < 4; k++) relay_group_tick(g[k], t, 10, 0, 0);
        pump(&b, g, 4, t, NULL, NULL);
    }
    relay_group_get_stats(g[0], &st);
    bad += check("a sealed group stops announcing itself, and still talks", st.hellos_tx == h0 && relay_group_radar(g[1], 14, row) == 2 && row[0].age_s < 1.5);
    for (int k = 0; k < 4; k++) relay_group_close(g[k]);
    printf("convoy self-test: %s\n", bad ? "FAILED" : "all passed");
    return bad ? 1 : 0;
}

int main(int argc, char **argv) {
    const char *code = NULL, *name = "car";
    struct { double t; const char *text; int sent; char acks[160]; int nacks; } order[4];
    int norder = 0, quiet = 0, opt;
    double secs = 1e9;
    while ((opt = getopt(argc, argv, "c:n:o:t:qTg")) != -1) {
        if (opt == 'c') code = optarg;
        else if (opt == 'n') name = optarg;
        else if (opt == 't') secs = atof(optarg);
        else if (opt == 'q') quiet = 1;
        else if (opt == 'T') return selftest();
        else if (opt == 'g') { char c[20]; relay_group_make_code(c); puts(c); return 0; }
        else if (opt == 'o' && norder < 4 && strchr(optarg, ':')) {
            memset(&order[norder], 0, sizeof order[0]);
            order[norder].t = atof(optarg); order[norder].text = strchr(optarg, ':') + 1;
            for (char *c = strchr(optarg, ':'); *c; c++) if (*c == '_') *c = ' ';
            norder++;
        } else { fprintf(stderr, "usage: convoy -c CODE -n NAME [-o T:TEXT]... [-t SECS] [-q] | -T | -g\n"); return 2; }
    }
    if (!code) { fprintf(stderr, "convoy: -c CODE (make one with convoy -g)\n"); return 2; }
    signal(SIGTERM, on_term);
    relay_t *r = relay_open();
    if (!r) { perror("convoy: relay_open (is relayd running?)"); return 1; }
    relay_subscribe(r, RELAY_T_PRIVATE, RELAY_T_PRIVATE);
    relay_group_t *g = relay_group_open(r, code, name);
    if (!g) { perror("convoy: relay_group_open"); return 1; }
    int fs = open(CAR_DEV_SENSE, O_RDONLY | O_NONBLOCK);

    float speed = 0; uint8_t lane = 0;
    double t0 = mono_s(), next_radar = 2;
    unsigned orders_read = 0;
    while (!stop) {
        double now = mono_s(), t = now - t0;
        if (t >= secs) break;
        struct car_sense s; ssize_t n = 0;
        while (fs != -1 && (n = read(fs, &s, sizeof s)) == sizeof s) { speed = s.speed; lane = s.lane; }
        if (fs != -1 && (n == 0 || (n == -1 && errno != EAGAIN && errno != EINTR))) break;   /* run over */
        relay_group_tick(g, now, speed, lane, 0);
        for (int i = 0; i < norder; i++)
            if (!order[i].sent && t >= order[i].t) {
                order[i].sent = 1;
                char buf[200]; uint32_t no = (uint32_t)i;
                memcpy(buf, &no, 4);
                size_t tl = strnlen(order[i].text, sizeof buf - 4);
                memcpy(buf + 4, order[i].text, tl);
                if (relay_group_send(g, GM_ORDER, buf, 4 + tl) != 0) perror("convoy: send");
                printf("convoy %s: t=%.1f s private order %d to the group: \"%s\"\n", name, t, i + 1, order[i].text);
            }
        if (!quiet && t >= next_radar) { print_radar(g, name, t, now); next_radar += 2; fflush(stdout); }
        struct relay_msg m;
        while (relay_recv(r, &m, 50) > 0) {
            uint16_t kind; char data[RELAY_GROUP_DATA_MAX + 1]; size_t len; int from;
            if (relay_group_take(g, &m, mono_s(), &kind, data, &len, &from) != 2) continue;
            struct relay_group_member who;
            relay_group_member_get(g, from, mono_s(), &who);
            if (kind == GM_ORDER && len > 4) {
                data[len] = 0; orders_read++;
                printf("convoy %s: t=%.1f s private order from %s: \"%s\"\n", name, mono_s() - t0, who.name[0] ? who.name : "a member", data + 4);
                char ack[4 + RELAY_GROUP_NAME] = { 0 };
                memcpy(ack, data, 4); strncpy(ack + 4, name, RELAY_GROUP_NAME);
                relay_group_send(g, GM_ACK, ack, sizeof ack);
            } else if (kind == GM_ACK && len >= 4) {
                uint32_t no; memcpy(&no, data, 4);
                char nm[RELAY_GROUP_NAME + 1] = { 0 };
                memcpy(nm, data + 4, len - 4 < RELAY_GROUP_NAME ? len - 4 : RELAY_GROUP_NAME);
                if (no < (uint32_t)norder && order[no].sent && !strstr(order[no].acks, nm)) {
                    snprintf(order[no].acks + strlen(order[no].acks), sizeof order[no].acks - strlen(order[no].acks),
                             "%s%s", order[no].nacks++ ? ", " : "", nm);
                }
            }
        }
    }
    struct relay_group_stats st;
    relay_group_get_stats(g, &st);
    struct relay_group_member row[RELAY_GROUP_MAX];
    int members = relay_group_radar(g, mono_s(), row);
    for (int i = 0; i < norder; i++)
        if (order[i].sent) printf("convoy %s: order %d \"%s\" acknowledged by %d: %s\n", name, i + 1, order[i].text, order[i].nacks,
                                  order[i].nacks ? order[i].acks : "nobody");
    printf("convoy %s: %d member%s found; private messages seen %u, opened %u, not for this car %u, replays dropped %u; "
           "other groups' hellos %u; orders read %u; sent %u hello, %u key, %u data\n", name, members, members == 1 ? "" : "s",
           st.seen, st.opened, st.not_ours, st.replays, st.bad_hello, orders_read, st.hellos_tx, st.keys_tx, st.data_tx);
    relay_group_close(g);
    relay_close(r);
    return 0;
}
