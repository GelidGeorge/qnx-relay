/* relay_conformance: does a Relay implementation follow docs/relay-protocol.md?
 *
 * Two QNX-enabled cars, nothing else on the air (scenario sim/scenarios/lab.json):
 *
 *   car 2, the device under test: carlink, relayd -k KEY, and `relay_conformance -l`, an app
 *     that subscribes to everything and reports back over Relay what relayd delivered to it
 *     (an ACK per message) and relayd's counters (on request).
 *   car 1, the tester: carlink only, no relayd, and `relay_conformance -k KEY`. It talks
 *     straight to the radio (/dev/radio, root only), like another car would. It builds
 *     frames by hand, good and bad, signs them itself, and checks for each one what the
 *     spec says must happen: delivered or not, passed on or not, which counter goes up.
 *     It also checks every frame the device under test sends: format, signatures, times.
 *
 * The tester is written from the protocol document, not from relayd's code: its frame
 * building and signing are its own, so it checks the spec, not relayd against itself.
 *
 * Usage: relay_conformance -l SECONDS              (device under test, run as root)
 *        relay_conformance -k KEYFILE [-v]         (tester, run as root, no relayd here)
 * The tester prints one PASS/FAIL line per check and exits 0 when all pass.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include "carlink.h"
#include "relay.h"
#include "relay_api.h"

/* the test's own message types (registered in relay_types.h) */
#define T_STATS_REQ  RELAY_TEST_T_STATS_REQ
#define T_STATS      RELAY_TEST_T_STATS
#define T_ACK        RELAY_TEST_T_ACK

struct __attribute__((packed)) ack {           /* "relayd delivered this to me" */
    uint32_t origin, msg_id;
    uint16_t type, len;
    uint8_t hops, where, flags, reserved;
};
struct stats_reply {                           /* all 4-byte fields: no padding */
    uint32_t nonce;
    uint32_t reconnects;
    struct relay_stats st;
};

/* ======================= device under test: the listener app ======================= */

static int listen_mode(double secs) {
    relay_t *r = NULL;
    for (int i = 0; i < 100 && !(r = relay_open()); i++) usleep(50000);
    if (!r) { perror("relay_conformance: /dev/relay"); return 1; }
    relay_subscribe(r, 0x0000, 0xFFFF);
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("conformance: device under test listening for %.0f s\n", secs);
    uint64_t end = car_now_ns() + (uint64_t)(secs * 1e9), next_hz = 0;
    unsigned acks = 0, replies = 0;
    struct relay_msg m;
    while (car_now_ns() < end) {
        if (car_now_ns() >= next_hz) {           /* a sample of this car's own safety traffic */
            struct relay_hazard hz = { .kind = HAZARD_STOPPED_OBJECT, .severity = SEVERITY_DANGER,
                                       .gap_dm = 300, .lanes_blocked = 1 };
            relay_send_hazard(r, &hz);
            next_hz = car_now_ns() + 1000000000ull;
        }
        ssize_t n = relay_recv(r, &m, 50);
        if (n < 0) continue;
        uint16_t t = m.in.env.type;
        if (t == T_STATS_REQ && n >= 4) {
            struct stats_reply rep = { .reconnects = relay_reconnects(r) };
            memcpy(&rep.nonce, m.payload, 4);
            relay_get_stats(r, &rep.st);
            if (relay_send(r, T_STATS, RELAY_MAKER_TEST, RELAY_NORMAL, 0, &rep, sizeof rep) == 0) replies++;
        } else if (t != T_STATS && t != T_ACK) {
            struct ack a = { m.in.env.origin, m.in.env.msg_id, t, m.in.env.len, m.in.env.hops, m.in.where, m.in.flags, 0 };
            if (relay_send(r, T_ACK, RELAY_MAKER_TEST, RELAY_NORMAL, 0, &a, sizeof a) == 0) acks++;
        }
    }
    printf("conformance: device under test done: %u deliveries acknowledged, %u counter reports\n", acks, replies);
    return 0;
}

/* ============================== tester: another car ============================== */

static uint8_t key[64];
static unsigned keylen;
static int radio = -1, verbose;
static int64_t sim_offset_ns;                  /* simulator time - CLOCK_MONOTONIC */
static int have_time;
static int sense_fd = -1;                      /* the car's sensor feed: the shared clock, like relayd */
static unsigned fails, passes;

#define CHECK(cond, ...) do { if (cond) { passes++; printf("PASS  " __VA_ARGS__); } \
                              else { fails++; printf("FAIL  " __VA_ARGS__); } printf("\n"); } while (0)

static uint32_t sim_ms(void) { return (uint32_t)(((int64_t)car_now_ns() + sim_offset_ns) / 1000000); }

static void hmac8(const uint8_t *data, size_t n, uint8_t out[RELAY_TAG_LEN]) {
    uint8_t md[EVP_MAX_MD_SIZE];
    unsigned mdlen = 0;
    HMAC(EVP_sha256(), key, (int)keylen, data, n, md, &mdlen);
    memcpy(out, md, RELAY_TAG_LEN);
}

/* Spec, "Frame on the air": the originator's tag covers the envelope with the fields cars
 * fill in on the way set to zero, then the payload. */
static void origin_tag(const struct relay_env *e, const uint8_t *payload, uint8_t out[RELAY_TAG_LEN]) {
    uint8_t buf[RELAY_FRAME_MAX];
    struct relay_env c = *e;
    c.sender = 0; c.hops = 0; c.age_us = 0; c.gap_ahead_dm = 0; c.gap_behind_dm = 0;
    c.speed_cms = 0; c.chain_dm = 0; c.chain_cars = 0; c.flags = 0;
    memcpy(buf, &c, sizeof c);
    memcpy(buf + sizeof c, payload, e->len);
    hmac8(buf, sizeof c + e->len, out);
}
/* ... and the hop tag covers the bytes "hop" then everything before it in the frame. */
static void hop_tag(const uint8_t *frame, size_t n, uint8_t out[RELAY_TAG_LEN]) {
    uint8_t buf[3 + RELAY_FRAME_MAX];
    memcpy(buf, "hop", 3);
    memcpy(buf + 3, frame, n);
    hmac8(buf, 3 + n, out);
}

/* ---- what the tester hears ---- */
#define MAXSEEN 4096
struct seen { struct relay_env e; uint8_t frame[RELAY_FRAME_MAX]; uint16_t n; uint32_t at_ms; };
static struct seen heard[MAXSEEN];
static unsigned nheard;
static uint32_t dut;                           /* device under test's current id (from its beacons) */
static unsigned dut_ids;                       /* how many ids seen (restart or rotation) */

static void pump(int ms) {
    uint64_t end = car_now_ns() + (uint64_t)ms * 1000000u;
    static struct car_radio_frame f;
    do {
        ssize_t n;
        struct car_sense cs;                    /* frames without an air-time stamp (radio_net): */
        while (sense_fd != -1 && read(sense_fd, &cs, sizeof cs) == (ssize_t)sizeof cs) {   /* clock from sensors */
            sim_offset_ns = (int64_t)cs.t_ns - (int64_t)cs.rx_mono_ns;
            have_time = 1;
        }
        while ((n = read(radio, &f, sizeof f)) > 0) {
            if (f.t_ns) {                       /* carlink's radio stamps the air time */
                sim_offset_ns = (int64_t)f.t_ns - (int64_t)f.rx_mono_ns;
                have_time = 1;
            }
            if (f.len < sizeof(struct relay_env) || nheard == MAXSEEN) continue;
            struct seen *s = &heard[nheard++];
            memcpy(&s->e, f.payload, sizeof s->e);
            memcpy(s->frame, f.payload, f.len);
            s->n = f.len;
            s->at_ms = sim_ms();
            if (s->e.type == RELAY_T_BEACON && s->e.hops == 0 && s->e.sender != dut) { dut = s->e.sender; dut_ids++; }
        }
        if (car_now_ns() < end) usleep(2000);
    } while (car_now_ns() < end);
}

static int send_frame(const uint8_t *frame, size_t n) {
    return write(radio, frame, n) == (ssize_t)n ? 0 : -1;
}

/* Frame builder. sign: 0 none, 1 good, 2 wrong. hop: 0 none, 1 good, 2 wrong. */
static size_t build(uint8_t *frame, struct relay_env e, const void *payload, int sign, int hop) {
    e.flags = (uint8_t)((sign ? RELAY_ENV_SIGNED : 0) | (hop ? RELAY_ENV_HOPSIG : 0));
    size_t n = sizeof e + e.len;
    memcpy(frame, &e, sizeof e);
    memcpy(frame + sizeof e, payload, e.len);
    if (sign) {
        origin_tag(&e, payload, frame + n);
        if (sign == 2) frame[n] ^= 0x5A;
        n += RELAY_TAG_LEN;
    }
    if (hop) {
        hop_tag(frame, n, frame + n);
        if (hop == 2) frame[n + 3] ^= 0x21;
        n += RELAY_TAG_LEN;
    }
    return n;
}

static uint32_t next_origin = 0xC0F00000u, nonce_ctr = 1;
static struct relay_env env_for(uint16_t type, int urgency, uint8_t hop_limit, uint16_t len) {
    uint32_t o = ++next_origin;
    return (struct relay_env){ .magic = RELAY_MAGIC, .version = RELAY_VERSION, .urgency = (uint8_t)urgency,
        .type = type, .origin = o, .msg_id = 1, .sender = o, .hops = 0, .hop_limit = hop_limit, .len = len,
        .gap_ahead_dm = RELAY_GAP_NONE, .gap_behind_dm = RELAY_GAP_NONE, .speed_cms = 2000,
        .chain_dm = 0, .chain_cars = 0, .time_ms = sim_ms() };
}

/* a signed message from the tester to the device under test (control traffic) */
static void send_control(uint16_t type, const void *p, uint16_t len) {
    uint8_t fr[RELAY_FRAME_MAX];
    struct relay_env e = env_for(type, RELAY_NORMAL, 0, len);
    e.maker = RELAY_MAKER_TEST;
    send_frame(fr, build(fr, e, p, 1, 1));
}

/* ask the device under test for relayd's counters */
static int get_stats(struct stats_reply *out) {
    for (int attempt = 0; attempt < 5; attempt++) {
        uint32_t nonce = nonce_ctr++;
        unsigned from = nheard;
        send_control(T_STATS_REQ, &nonce, sizeof nonce);
        for (int w = 0; w < 30; w++) {
            pump(10);
            for (unsigned i = from; i < nheard; i++) {
                struct seen *s = &heard[i];
                if (s->e.type != T_STATS || s->e.len < sizeof *out) continue;
                memcpy(out, s->frame + sizeof s->e, sizeof *out);
                if (out->nonce == nonce) return 0;
            }
        }
    }
    return -1;
}

/* the device under test's ACKs for (origin, msg_id) since heard[from] */
static int acks_for(unsigned from, uint32_t origin, uint32_t msg_id, struct ack *last) {
    int k = 0;
    for (unsigned i = from; i < nheard; i++) {
        struct seen *s = &heard[i];
        if (s->e.type != T_ACK || s->e.len < sizeof(struct ack)) continue;
        struct ack a;
        memcpy(&a, s->frame + sizeof s->e, sizeof a);
        if (a.origin == origin && a.msg_id == msg_id) { k++; if (last) *last = a; }
    }
    return k;
}
/* copies of (origin, msg_id) the device under test passed on, since heard[from] */
static struct seen *relayed_copy(unsigned from, uint32_t origin, uint32_t msg_id, int *count) {
    struct seen *found = NULL;
    *count = 0;
    for (unsigned i = from; i < nheard; i++) {
        struct seen *s = &heard[i];
        if (s->e.origin == origin && s->e.msg_id == msg_id && s->e.sender == dut) { (*count)++; if (!found) found = s; }
    }
    return found;
}

/* does a frame heard on the air carry both valid tags? */
static int frame_tags_ok(const struct seen *s, int *origin_ok, int *hop_ok) {
    size_t base = sizeof s->e + s->e.len;
    *origin_ok = *hop_ok = 0;
    if (!(s->e.flags & RELAY_ENV_SIGNED) || !(s->e.flags & RELAY_ENV_HOPSIG) || s->n < base + 2 * RELAY_TAG_LEN) return 0;
    uint8_t t[RELAY_TAG_LEN];
    origin_tag(&s->e, s->frame + sizeof s->e, t);
    *origin_ok = memcmp(t, s->frame + base, RELAY_TAG_LEN) == 0;
    hop_tag(s->frame, base + RELAY_TAG_LEN, t);
    *hop_ok = memcmp(t, s->frame + base + RELAY_TAG_LEN, RELAY_TAG_LEN) == 0;
    return *origin_ok && *hop_ok;
}

/* counters that moved between two reports, minus the second report's own request (one
 * more message received, delivered, and not passed on: hop limit 0) */
struct delta { long rx, rx_bad, dup, delivered, relayed, hop_limited, bad_sig, stale, tampered; };
static struct delta diff(const struct relay_stats *a, const struct relay_stats *b) {
    return (struct delta){ (long)b->rx - a->rx - 1, (long)b->rx_bad - a->rx_bad, (long)b->dup - a->dup,
        (long)b->delivered - a->delivered - 1, (long)b->relayed - a->relayed, (long)b->hop_limited - a->hop_limited - 1,
        (long)b->bad_sig - a->bad_sig, (long)b->stale - a->stale, (long)b->tampered - a->tampered };
}
static void show(const struct delta *d) {
    if (verbose) printf("      counters: rx %+ld bad %+ld dup %+ld delivered %+ld relayed %+ld hop-limited %+ld "
                        "bad-sig %+ld stale %+ld tampered %+ld\n", d->rx, d->rx_bad, d->dup, d->delivered,
                        d->relayed, d->hop_limited, d->bad_sig, d->stale, d->tampered);
}

/* One drop case: send the frame, expect no delivery, no copy passed on, and `which`
 * counter up by one (and no other drop counter). */
enum { C_BAD, C_SIG, C_STALE, C_TAMPER, C_DUP };
static const char *cname[] = { "malformed (rx_bad)", "bad signature (bad_sig)", "too old (stale)",
                               "changed on the way (tampered)", "duplicate (dup)" };
static void expect_drop(const char *what, const uint8_t *frame, size_t n, int which) {
    struct stats_reply a, b;
    if (get_stats(&a) != 0) { CHECK(0, "%s: device under test did not report its counters", what); return; }
    unsigned from = nheard;
    struct relay_env e;
    memcpy(&e, frame, n >= sizeof e ? sizeof e : n);
    send_frame(frame, n);
    pump(200);
    if (get_stats(&b) != 0) { CHECK(0, "%s: device under test stopped answering", what); return; }
    struct delta d = diff(&a.st, &b.st);
    show(&d);
    long got[] = { d.rx_bad, d.bad_sig, d.stale, d.tampered, d.dup };
    int others = 0;
    for (int i = 0; i < 5; i++) if (i != which && got[i]) others = 1;
    int copies = 0;
    if (n >= sizeof e) relayed_copy(from, e.origin, e.msg_id, &copies);
    int delivered = n >= sizeof e ? acks_for(from, e.origin, e.msg_id, NULL) : 0;
    if (got[which] == 1 && !others && !delivered && !copies && d.delivered == 0) {
        CHECK(1, "%-46s dropped as %s", what, cname[which]);
        return;
    }
    char counted[160] = "";
    for (int i = 0; i < 5; i++)
        if (got[i]) snprintf(counted + strlen(counted), sizeof counted - strlen(counted), "%s%s", *counted ? ", " : "", cname[i]);
    CHECK(0, "%-46s must be dropped as %s; instead:%s%s counted as %s", what, cname[which],
          delivered || d.delivered ? " DELIVERED to the app," : "", copies ? " PASSED ON to other cars," : "",
          *counted ? counted : "nothing");
}

static void tests(void) {
    uint8_t fr[RELAY_FRAME_MAX], fr2[RELAY_FRAME_MAX];
    struct relay_hazard hz = { .kind = HAZARD_STOPPED_OBJECT, .severity = SEVERITY_DANGER, .gap_dm = 250,
                               .closing_cms = 1500, .origin_speed_cms = 2000, .lanes_blocked = 1 };
    struct stats_reply a, b;
    struct ack ak;
    int copies;
    struct seen *c;

    printf("\n-- what the device under test sends\n");
    pump(1500);                                         /* beacons and its sample hazard */
    CHECK(dut != 0, "device under test is on the air (beacons heard; id %08x)", dut);
    unsigned beacons = 0, beacons_ok = 0, hz_n = 0, hz_ok = 0, fresh = 0;
    for (unsigned i = 0; i < nheard; i++) {
        struct seen *s = &heard[i];
        if (s->e.sender != dut) continue;
        int ook, hok, good = s->e.magic == RELAY_MAGIC && s->e.version == RELAY_VERSION && frame_tags_ok(s, &ook, &hok);
        if (s->e.type == RELAY_T_BEACON) {
            beacons++;
            beacons_ok += good && s->e.hops == 0 && s->e.hop_limit == 0 && s->e.origin == s->e.sender &&
                          s->e.urgency == RELAY_NORMAL;
        } else if (s->e.type == RELAY_T_HAZARD) {
            hz_n++;
            hz_ok += good && s->e.urgency == RELAY_SAFETY && s->e.hops == 0 && s->e.origin == s->e.sender &&
                     s->e.len == sizeof(struct relay_hazard) && s->e.hop_limit <= RELAY_HOP_LIMIT_MAX;
            int32_t age = (int32_t)(s->at_ms - s->e.time_ms);
            fresh += age >= -20 && age < 100;
        }
    }
    CHECK(beacons >= 10 && beacons_ok == beacons, "beacons: %u heard in 1.5 s (spec: 10 per second), %u well formed and signed (both tags), never relayed", beacons, beacons_ok);
    CHECK(hz_n >= 1 && hz_ok == hz_n, "own hazard warnings: %u heard, %u well formed: SAFETY, hops 0, both tags valid", hz_n, hz_ok);
    CHECK(hz_n >= 1 && fresh == hz_n, "own hazard warnings carry the send time (%u of %u within 100 ms of the air time)", fresh, hz_n);

    printf("\n-- messages that must be taken in\n");
    struct relay_env e = env_for(RELAY_T_HAZARD, RELAY_SAFETY, 8, sizeof hz);
    size_t n1 = build(fr, e, &hz, 1, 1);
    memcpy(fr2, fr, n1);
    get_stats(&a);
    unsigned from = nheard;
    send_frame(fr, n1);
    pump(200);
    get_stats(&b);
    struct delta d = diff(&a.st, &b.st);
    show(&d);
    int k = acks_for(from, e.origin, e.msg_id, &ak);
    CHECK(k == 1 && ak.hops == 0 && ak.type == RELAY_T_HAZARD && ak.len == sizeof hz, "signed hazard warning: delivered once to the app");
    c = relayed_copy(from, e.origin, e.msg_id, &copies);
    int ook = 0, hok = 0;
    if (c) frame_tags_ok(c, &ook, &hok);
    CHECK(copies == 1 && c && c->e.hops == 1 && c->e.hop_limit == 8 && c->e.time_ms == e.time_ms,
          "... passed on once, hops 0 -> 1, hop limit and send time unchanged");
    CHECK(c && memcmp(c->frame + sizeof c->e, &hz, sizeof hz) == 0 && ook,
          "... payload unchanged and the ORIGINATOR's tag forwarded as it was");
    CHECK(c && hok && c->e.sender == dut, "... with the passing car's own valid hop tag, in its own name");
    CHECK(c && c->e.age_us > 0 && c->e.chain_dm != 0, "... time spent inside the car added (age %u us), chain filled in", c ? c->e.age_us : 0);
    CHECK(d.relayed == 1 && d.dup == 0, "... relayd counted it: relayed +%ld", d.relayed);
    if (verbose && c) printf("      passed on %u ms after we sent it\n", c->at_ms - e.time_ms);

    expect_drop("the same frame again", fr2, n1, C_DUP);

    e = env_for(RELAY_T_HAZARD, RELAY_SAFETY, 8, sizeof hz);
    e.sender = 0xA5A5A5A5u; e.hops = 2;                 /* already passed on twice by other cars */
    n1 = build(fr, e, &hz, 1, 1);
    from = nheard; send_frame(fr, n1); pump(200);
    c = relayed_copy(from, e.origin, e.msg_id, &copies);
    CHECK(acks_for(from, e.origin, e.msg_id, &ak) == 1 && ak.hops == 2 && copies == 1 && c && c->e.hops == 3,
          "a copy another car passed on (hops 2): delivered, passed on with hops 3");

    e = env_for(RELAY_T_HAZARD, RELAY_SAFETY, 3, sizeof hz);
    e.sender = 0xA5A5A5A6u; e.hops = 3;
    n1 = build(fr, e, &hz, 1, 1);
    get_stats(&a); from = nheard; send_frame(fr, n1); pump(200); get_stats(&b);
    d = diff(&a.st, &b.st); show(&d);
    relayed_copy(from, e.origin, e.msg_id, &copies);
    CHECK(acks_for(from, e.origin, e.msg_id, NULL) == 1 && copies == 0 && d.hop_limited == 1,
          "hops == hop limit: delivered, NOT passed on (hop_limited +%ld)", d.hop_limited);

    struct relay_manoeuvre mv = { .op = MNV_REQUEST, .what = MNV_MAKE_GAP, .from_lane = 0, .to_lane = 1, .nonce = 77 };
    e = env_for(RELAY_T_MANOEUVRE, RELAY_SAFETY, 0, sizeof mv);
    n1 = build(fr, e, &mv, 1, 1);
    from = nheard; send_frame(fr, n1); pump(200);
    relayed_copy(from, e.origin, e.msg_id, &copies);
    CHECK(acks_for(from, e.origin, e.msg_id, NULL) == 1 && copies == 0, "manoeuvre request (hop limit 0): delivered, not passed on");

    uint8_t road[8] = { 80, 0, 0, 1 };
    e = env_for(MAKERA_T_ROAD_SURFACE, RELAY_NORMAL, 2, sizeof road);
    e.maker = RELAY_MAKER_A;
    n1 = build(fr, e, road, 1, 1);
    from = nheard; send_frame(fr, n1); pump(300);
    c = relayed_copy(from, e.origin, e.msg_id, &copies);
    CHECK(acks_for(from, e.origin, e.msg_id, NULL) == 1 && copies == 1 && c && c->e.urgency == RELAY_NORMAL && c->e.maker == RELAY_MAKER_A,
          "car-maker message (NORMAL, hop limit 2): delivered, passed on through the queue, maker kept");

    printf("\n-- messages that must be dropped (not delivered, not passed on)\n");
    e = env_for(RELAY_T_HAZARD, RELAY_SAFETY, 8, sizeof hz);
    expect_drop("originator's tag wrong", fr, build(fr, e, &hz, 2, 1), C_SIG);
    e = env_for(RELAY_T_HAZARD, RELAY_SAFETY, 8, sizeof hz);
    expect_drop("not signed at all", fr, build(fr, e, &hz, 0, 0), C_SIG);
    e = env_for(RELAY_T_HAZARD, RELAY_SAFETY, 8, sizeof hz);
    expect_drop("hop tag wrong", fr, build(fr, e, &hz, 1, 2), C_TAMPER);
    e = env_for(RELAY_T_HAZARD, RELAY_SAFETY, 8, sizeof hz);
    expect_drop("hop tag missing", fr, build(fr, e, &hz, 1, 0), C_TAMPER);
    e = env_for(RELAY_T_HAZARD, RELAY_SAFETY, 8, sizeof hz);
    n1 = build(fr, e, &hz, 1, 1);
    ((struct relay_env *)fr)->gap_behind_dm = 5;        /* a field changed after signing */
    expect_drop("a car-filled field changed after signing", fr, n1, C_TAMPER);
    e = env_for(RELAY_T_HAZARD, RELAY_SAFETY, 8, sizeof hz);
    e.time_ms -= 2000;
    expect_drop("sent 2 s ago (a replay)", fr, build(fr, e, &hz, 1, 1), C_STALE);
    e = env_for(RELAY_T_HAZARD, RELAY_SAFETY, 8, sizeof hz);
    e.time_ms += 2000;
    expect_drop("dated 2 s in the future", fr, build(fr, e, &hz, 1, 1), C_STALE);
    e = env_for(RELAY_T_HAZARD, RELAY_SAFETY, 8, sizeof hz);
    e.magic = 0x5858;
    expect_drop("wrong magic", fr, build(fr, e, &hz, 1, 1), C_BAD);
    e = env_for(RELAY_T_HAZARD, RELAY_SAFETY, 8, sizeof hz);
    e.version = 2;
    expect_drop("old protocol version 2", fr, build(fr, e, &hz, 1, 1), C_BAD);
    e = env_for(RELAY_T_HAZARD, RELAY_SAFETY, 8, sizeof hz);
    n1 = build(fr, e, &hz, 1, 1);
    ((struct relay_env *)fr)->len = 900;                /* claims more payload than the frame has */
    expect_drop("length field longer than the frame", fr, n1, C_BAD);
    expect_drop("frame shorter than an envelope", fr, 20, C_BAD);
    e = env_for(RELAY_T_HAZARD, RELAY_NORMAL, 8, sizeof hz);
    expect_drop("safety type sent at NORMAL urgency", fr, build(fr, e, &hz, 1, 1), C_BAD);
    e = env_for(MAKERA_T_ROAD_SURFACE, RELAY_SAFETY, 2, sizeof road);
    e.maker = RELAY_MAKER_A;
    expect_drop("car-maker type sent at SAFETY urgency", fr, build(fr, e, road, 1, 1), C_BAD);
    e = env_for(MAKERA_T_ROAD_SURFACE, 7, 2, sizeof road);
    expect_drop("urgency 7 (no such urgency)", fr, build(fr, e, road, 1, 1), C_BAD);
    e = env_for(RELAY_T_HAZARD, RELAY_SAFETY, 200, sizeof hz);
    expect_drop("hop limit 200 (over the maximum 16)", fr, build(fr, e, &hz, 1, 1), C_BAD);
    e = env_for(RELAY_T_HAZARD, RELAY_SAFETY, 4, sizeof hz);
    e.hops = 6; e.sender = 0xA5A5A5A7u;
    expect_drop("hops already past the hop limit", fr, build(fr, e, &hz, 1, 1), C_BAD);
    struct relay_beacon bc = { 0 };
    e = env_for(RELAY_T_BEACON, RELAY_NORMAL, 0, 4);
    e.hops = 1; e.sender = 0xA5A5A5A8u;
    expect_drop("beacon claiming to be passed on (hops 1)", fr, build(fr, e, &bc, 1, 1), C_BAD);
    e = env_for(RELAY_T_BEACON, RELAY_NORMAL, 0, 4);
    e.sender = 0xA5A5A5A9u;
    expect_drop("beacon sent in another car's name", fr, build(fr, e, &bc, 1, 1), C_DUP);

    printf("\n-- garbage: 3000 random frames\n");
    uint32_t id_before = dut;
    unsigned ids_before = dut_ids;
    get_stats(&a);
    from = nheard;
    srandom(12345);
    for (int i = 0; i < 3000; i++) {
        size_t n = 1 + (size_t)(random() % 400);
        for (size_t j = 0; j < n; j++) fr[j] = (uint8_t)random();
        if (i % 2 && n >= sizeof(struct relay_env)) {   /* half look like Relay frames */
            struct relay_env *g = (struct relay_env *)fr;
            g->magic = RELAY_MAGIC; g->version = RELAY_VERSION;
            g->origin = 0xF0000000u | (uint32_t)i;
            g->len = (uint16_t)(random() % (n - sizeof *g + 1));
            if (i % 4 == 1) { g->urgency = RELAY_SAFETY; g->type = RELAY_T_HAZARD; g->hop_limit = 8; g->hops = 0; }
        }
        send_frame(fr, n);
        if (i % 50 == 49) pump(5);
    }
    pump(1500);                                         /* the shared channel drains */
    int alive = get_stats(&b) == 0;
    d = alive ? diff(&a.st, &b.st) : (struct delta){ 0 };
    show(&d);
    unsigned garbage_acks = 0;
    for (unsigned i = from; i < nheard; i++) {
        struct seen *s = &heard[i];
        struct ack x;
        if (s->e.type == T_ACK && s->e.len >= sizeof x) {
            memcpy(&x, s->frame + sizeof s->e, sizeof x);
            if ((x.origin & 0xF0000000u) == 0xF0000000u) garbage_acks++;
        }
    }
    CHECK(alive && dut == id_before && dut_ids == ids_before && b.reconnects == a.reconnects,
          "relayd still running, never restarted (same id, app never had to reconnect)");
    CHECK(alive && garbage_acks == 0 && d.relayed == 0, "nothing delivered, nothing passed on (%ld taken as malformed, %ld bad signature, %ld changed on the way)",
          d.rx_bad, d.bad_sig, d.tampered);
}

static int test_mode(const char *keyfile) {
    FILE *kf = fopen(keyfile, "rb");
    if (!kf || (keylen = (unsigned)fread(key, 1, sizeof key, kf)) == 0) { fprintf(stderr, "relay_conformance: no key in %s\n", keyfile); return 1; }
    fclose(kf);
    radio = open(CAR_DEV_RADIO, O_RDWR | O_NONBLOCK);
    sense_fd = open(CAR_DEV_SENSE, O_RDONLY | O_NONBLOCK);
    if (radio == -1) { perror("relay_conformance: /dev/radio (needs root)"); return 1; }
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("conformance: tester, checking against docs/relay-protocol.md (version %u)\n", RELAY_VERSION);
    for (int i = 0; i < 100 && !(have_time && dut); i++) pump(50);   /* wait for the device under test */
    if (!dut) { printf("FAIL  no device under test on the air\n"); return 1; }
    pump(1000);                                          /* let its listener app start */
    nheard = 0;
    tests();
    printf("\nconformance: %u passed, %u failed\n", passes, fails);
    return fails ? 1 : 0;
}

int main(int argc, char **argv) {
    int opt;
    const char *keyfile = NULL;
    double listen_s = -1;
    while ((opt = getopt(argc, argv, "l:k:v")) != -1) {
        if (opt == 'l') listen_s = atof(optarg);
        else if (opt == 'k') keyfile = optarg;
        else if (opt == 'v') verbose = 1;
        else { fprintf(stderr, "usage: relay_conformance -l SECONDS | -k KEYFILE [-v]\n"); return 2; }
    }
    if (listen_s > 0) return listen_mode(listen_s);
    if (keyfile) return test_mode(keyfile);
    fprintf(stderr, "usage: relay_conformance -l SECONDS | -k KEYFILE [-v]\n");
    return 2;
}
