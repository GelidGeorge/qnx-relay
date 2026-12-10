/* relayd: the Relay car-to-car message layer, as a QNX resource manager at /dev/relay.
 * API and on-air format: include/relay.h.
 *
 * Threads (all SCHED_FIFO):
 *   radio-rx   (45) blocking read of /dev/radio. Drops duplicates, works out where the
 *                   originator is, delivers to local apps, and passes SAFETY messages on
 *                   at once (hop by hop, up to the hop limit).
 *   sensing    (25) blocking read of /dev/vehicle/sense + lidar: own speed and lidar gaps
 *                   ahead/behind. Sends a beacon every 100 ms. Rotates the car's id.
 *   tx-queue   (15) sends queued NORMAL then BULK messages (BULK rate-limited).
 *   dispatch        serves /dev/relay. A SAFETY write is transmitted inside the write
 *                   call, so it runs at the writing app's priority (QNX message passing
 *                   gives the server thread the client's priority).
 *
 * Usage: relayd [-r ROTATE_S] [-m NORMAL_PER_S] [-b BULK_PER_S] [-k KEYFILE] [-O] [-I] [-n] [-v]
 *   -k KEYFILE  sign every message (HMAC-SHA256, 8-byte tag) and drop unsigned or wrongly
 *               signed ones. The originator signs the parts relays never change, including
 *               its send time, and relays forward the tag. Signed messages older than
 *               FRESH_MS are dropped, so a recorded warning cannot be replayed later.
 *               Each car that transmits a copy also adds a hop tag over the whole frame,
 *               so the fields it fills in on the way (its id, lidar gaps, speed, the
 *               distance along the chain) cannot be changed by anyone without the key.
 *               (Production would use per-vehicle certificates, IEEE 1609.2.)
 *   -c CERTDIR  per-vehicle certificates in place of the shared key (relay_cert.h): every
 *               message carries its originator's ECDSA P-256 signature and certificate, and
 *               the transmitting car's signature over the whole frame. Messages from an
 *               unknown authority, a revoked certificate, or with a Relay id that another
 *               certificate is using are dropped. No secret is shared between cars.
 *   -O          EXPERIMENT: originator's tag only, no hop tag (how Relay signed before).
 *
 * Who may send what (checked on every write to /dev/relay):
 *   - safety types (0x0000-0x00FF) only with RELAY_SAFETY, and RELAY_SAFETY only for them;
 *   - RELAY_SAFETY only from a process holding the QNX custom ability "relay/safety".
 *     relayd creates it for root only (procmgr_ability_create), so a car maker's app
 *     started as an ordinary user can share data but can never send a safety message.
 *   -I          EXPERIMENT: priority inheritance off on /dev/relay's channel
 *               (_NTO_CHF_FIXED_PRIORITY). App requests are served at relayd's own low
 *               base priority, so any busier app in between delays safety messages.
 *   -n          EXPERIMENT: one queue for everything; safety waits behind bulk data.
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

struct r_attr;
struct r_ocb;
#define IOFUNC_ATTR_T struct r_attr
#define IOFUNC_OCB_T  struct r_ocb
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>

#include "carlink.h"
#include "relay.h"
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include "relay_cert.h"

/* ---------- tunables ---------- */
#define BEACON_EVERY_TICKS  10         /* 100 Hz updates -> beacon at 10 Hz */
#define NEIGH_FRESH_NS      300000000ull
#define DUP_WAYS            4          /* entries per group in the duplicate table */
#define DUP_GROUPS          2048
#define DUP_KEEP_NS         10000000000ull
#define CLIENT_RING         64
#define MAX_SUBS            8
#define TXQ_LEN             64
#define RSSI_AT_1M          (-40.0)    /* radio model: matches sim/world.py */
#define PATHLOSS_EXP        2.0
#define GAP_HOLD_NS         300000000ull  /* keep a lidar gap through missed returns (fog) */
#define GAP_MATCH_M         0.6        /* + 5% of the gap: both cars measure the same gap */
#define RSSI_DIST_RATIO     1.5        /* radio distance may be at most 1.5x the lidar one */
#define FRESH_MS            1000       /* signed messages older than this are replays */

struct r_attr { iofunc_attr_t a; };
struct slot { struct relay_in in; uint8_t payload[RELAY_MAX_PAYLOAD]; };
struct r_ocb {
    iofunc_ocb_t o;
    struct r_ocb *next;
    struct relay_sub subs[MAX_SUBS];
    int nsubs;
    struct slot ring[CLIENT_RING];
    uint32_t head, tail;               /* head - tail = messages waiting */
    uint32_t dropped;
    int safety_ok;                     /* -1 not checked yet, 0 no, 1 holds "relay/safety" */
};

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static struct r_ocb *clients;
static struct relay_stats st;
static int verbose;

/* this car */
static uint32_t my_id;
static uint32_t msg_ctr;
static float my_speed, gap_ahead = NAN, gap_behind = NAN, car_len = 4.5f, sight_m;
static int radio_fd = -1;
static int safety_ability = -1;                /* QNX custom ability id for "relay/safety" */

/* Shared vehicle time, taken from the vehicle updates (in a real car: the radio's or the
 * vehicle network's synchronised clock; time only, not position). 0 = not known yet. */
static uint64_t net_ns, net_at_ns;

/* neighbours heard by beacon */
#define MAX_NEIGH 32
struct neigh {
    uint32_t id;
    uint64_t seen_ns;
    float gap_ahead, gap_behind, speed;
    int16_t rssi;
    struct relay_beacon b;
};
static struct neigh neigh[MAX_NEIGH];
static uint32_t pred_id;                       /* car directly ahead, 0 = unknown */
static struct relay_ahead ahead[RELAY_AHEAD_MAX];
static int nahead;

/* duplicate suppression: (origin, msg_id) seen recently */
static struct dup { uint32_t origin, msg_id; uint64_t t; uint8_t where; } dups[DUP_GROUPS * DUP_WAYS];

/* queued NORMAL/BULK transmissions */
struct txq_item {
    struct relay_env env;
    uint64_t queued_ns;
    int has_tag;                               /* relayed copy: forward the originator's tag */
    uint8_t tag[RELAY_SIG_LEN + RELAY_CERT_LEN];
    uint8_t payload[RELAY_MAX_PAYLOAD];
};
static struct txq_item txq[2][TXQ_LEN];        /* [0] NORMAL, [1] BULK */
static uint32_t txq_head[2], txq_tail[2];
static pthread_cond_t txq_cv = PTHREAD_COND_INITIALIZER;
/* Rate limits for everything that is not safety, own and relayed copies alike: the radio
 * channel is shared by every car, and without a limit one app flooding NORMAL messages
 * (relayed by its neighbours) fills the air and safety frames wait behind it there, where
 * this car's queues can't help. (Real V2X does the same: ETSI decentralized congestion
 * control limits each station's rate; 802.11p EDCA gives safety frames first access.) */
static int normal_per_s = 100, bulk_per_s = 50;
static unsigned mode;                           /* RELAY_MODE_* */
static uint8_t key[64];
static unsigned keylen;
static struct relay_identity ident;             /* -c: this car's key and certificate */
static int certs;
#define ORIGIN_BLOCK (RELAY_SIG_LEN + RELAY_CERT_LEN)   /* -c: originator's signature + certificate */
/* what a relay forwards untouched after the payload: the originator's tag or signature block */
static size_t origin_len(void) { return certs ? ORIGIN_BLOCK : keylen ? RELAY_TAG_LEN : 0; }

/* -c: which certificate uses which Relay id. Ids rotate and are random, so two honest cars
 * do not share one; a car that sends under an id another certificate is using (to pose as
 * a neighbour, or as the car that raised a warning) is dropped. Used by the radio thread. */
#define ID_OWNERS 64
#define ID_OWNER_KEEP_NS 2000000000ull
static struct id_owner { uint32_t id, serial; uint64_t t; } id_owners[ID_OWNERS];
static int id_owner_ok(uint32_t id, uint32_t serial, uint64_t now) {
    struct id_owner *o = &id_owners[(id ^ id >> 7 ^ id >> 15) % ID_OWNERS];
    if (o->id == id && o->serial != serial && now - o->t < ID_OWNER_KEEP_NS) return 0;
    *o = (struct id_owner){ id, serial, now };
    return 1;
}

/* readers blocked on /dev/relay */
#define MAX_WAIT 32
static struct waiter { rcvid_t rcvid; struct r_ocb *ocb; size_t nbytes; } waiters[MAX_WAIT];
static int nwait;
static int wake_coid = -1, wake_code = -1;

static uint64_t now_ns(void) { return car_now_ns(); }
static uint32_t rand_id(void) {
    uint32_t id;
    do { id = (uint32_t)random() ^ ((uint32_t)ClockCycles() << 7); } while (id == 0);
    return id;
}
static uint32_t net_now_ms(void) {
    return net_at_ns ? (uint32_t)((net_ns + (car_now_ns() - net_at_ns)) / 1000000u) : 0;
}
static int16_t to_dm(float m) { return isnan(m) ? RELAY_GAP_NONE : (int16_t)fminf(m * 10.0f, 32767); }
static float from_dm(int16_t dm) { return dm < 0 ? NAN : dm / 10.0f; }

/* ---------- transmit ---------- */

/* Signature over the parts of a message that relays never change. */
static size_t origin_bytes(const struct relay_env *e, const void *payload, uint8_t *buf) {
    struct relay_env c = *e;
    c.sender = 0; c.hops = 0; c.age_us = 0; c.gap_ahead_dm = 0; c.gap_behind_dm = 0;
    c.speed_cms = 0; c.chain_dm = 0; c.chain_cars = 0; c.flags = 0;
    memcpy(buf, &c, sizeof c);
    memcpy(buf + sizeof c, payload, e->len);
    return sizeof c + e->len;
}
static void make_tag(const struct relay_env *e, const void *payload, uint8_t tag[RELAY_TAG_LEN]) {
    uint8_t buf[RELAY_FRAME_MAX], md[EVP_MAX_MD_SIZE];
    unsigned mdlen = 0;
    size_t n = origin_bytes(e, payload, buf);
    HMAC(EVP_sha256(), key, (int)keylen, buf, n, md, &mdlen);
    memcpy(tag, md, RELAY_TAG_LEN);
}
/* What the transmitting car signs: everything before its signature in the frame. */
static size_t hop_bytes(const uint8_t *frame, size_t n, uint8_t *buf) {
    memcpy(buf, "hop", 3);                              /* never equal to what an originator signs */
    memcpy(buf + 3, frame, n);
    return 3 + n;
}

/* Hop tag: the transmitting car's signature over everything before it in the frame. */
static void make_hop_tag(const uint8_t *frame, size_t n, uint8_t tag[RELAY_TAG_LEN]) {
    uint8_t buf[3 + RELAY_FRAME_MAX], md[EVP_MAX_MD_SIZE];
    unsigned mdlen = 0;
    HMAC(EVP_sha256(), key, (int)keylen, buf, (int)hop_bytes(frame, n, buf), md, &mdlen);
    memcpy(tag, md, RELAY_TAG_LEN);
}
static int hop_tags(void) { return keylen && !(mode & RELAY_MODE_ORIGIN_ONLY); }

/* Stamp this car's live data into the envelope and write it to the radio. Caller holds mu.
 * `tag`: the originator's signature to forward (relayed copies), or NULL to sign now. */
/* Fill in this car's live fields. Caller holds mu. `first`: first time on the air, so stamp
 * the send time now, not when queued (time spent waiting in a queue isn't "old"). */
static void stamp(struct relay_env *e, int first) {
    e->sender = my_id;
    e->gap_ahead_dm = to_dm(gap_ahead);
    e->gap_behind_dm = to_dm(gap_behind);
    e->speed_cms = (uint16_t)fminf(my_speed * 100.0f, 65535);
    if (keylen || certs) e->flags |= RELAY_ENV_SIGNED;
    if (hop_tags() || certs) e->flags |= RELAY_ENV_HOPSIG; else e->flags &= (uint8_t)~RELAY_ENV_HOPSIG;
    e->flags &= (uint8_t)~(RELAY_ENV_CERT | RELAY_ENV_HOPCERT);
    if (certs) e->flags |= first ? RELAY_ENV_CERT : RELAY_ENV_CERT | RELAY_ENV_HOPCERT;
    if (first) e->time_ms = net_now_ms();
}

/* Build the frame and sign it: envelope, payload, originator's tag (`tag` to forward, or
 * NULL to sign now), hop tag. Needs no lock (the key never changes). Returns its length. */
static size_t seal(const struct relay_env *e, const void *payload, const uint8_t *tag, uint8_t *frame) {
    size_t n = sizeof *e + e->len;
    memcpy(frame, e, sizeof *e);
    memcpy(frame + sizeof *e, payload, e->len);
    if (certs) {
        uint8_t buf[3 + RELAY_FRAME_MAX];
        if (tag) memcpy(frame + n, tag, ORIGIN_BLOCK);              /* a relayed copy: forward it */
        else {
            if (relay_sign(&ident, buf, origin_bytes(e, payload, buf), frame + n) != 0) memset(frame + n, 0, RELAY_SIG_LEN);
            memcpy(frame + n + RELAY_SIG_LEN, &ident.cert, RELAY_CERT_LEN);
        }
        n += ORIGIN_BLOCK;
        if (relay_sign(&ident, buf, hop_bytes(frame, n, buf), frame + n) != 0) memset(frame + n, 0, RELAY_SIG_LEN);
        n += RELAY_SIG_LEN;
        if (tag) { memcpy(frame + n, &ident.cert, RELAY_CERT_LEN); n += RELAY_CERT_LEN; }
    } else if (keylen) {
        if (tag) memcpy(frame + n, tag, RELAY_TAG_LEN);
        else make_tag(e, payload, frame + n);
        n += RELAY_TAG_LEN;
        if (hop_tags()) { make_hop_tag(frame, n, frame + n); n += RELAY_TAG_LEN; }
    }
    return n;
}

/* Stamp, sign and send now. Caller holds mu. */
static void transmit_tagged(struct relay_env *e, const void *payload, const uint8_t *tag) {
    uint8_t frame[RELAY_FRAME_MAX];
    stamp(e, !tag);
    size_t n = seal(e, payload, tag, frame);
    if (write(radio_fd, frame, n) > 0 && e->urgency < RELAY_NURGENCY)
        st.tx[e->urgency]++;
}
static void transmit(struct relay_env *e, const void *payload) { transmit_tagged(e, payload, NULL); }

static int txq_put(int u, const struct relay_env *e, const void *payload, const uint8_t *tag) {
    int q = (u == RELAY_BULK) || (mode & RELAY_MODE_ONE_QUEUE);
    if (txq_head[q] - txq_tail[q] >= TXQ_LEN) { st.queue_full++; return -1; }
    struct txq_item *it = &txq[q][txq_head[q]++ % TXQ_LEN];
    it->env = *e;
    it->queued_ns = now_ns();
    it->has_tag = tag != NULL;
    if (tag) memcpy(it->tag, tag, origin_len());
    memcpy(it->payload, payload, e->len);
    pthread_cond_signal(&txq_cv);
    return 0;
}

static void *tx_thread(void *arg) {
    uint64_t next_normal = 0, next_bulk = 0;
    pthread_mutex_lock(&mu);
    for (;;) {
        int q = -1;
        uint64_t now = now_ns();
        if (txq_head[0] != txq_tail[0] && now >= next_normal) q = 0;
        else if (txq_head[1] != txq_tail[1] && now >= next_bulk) q = 1;
        if (q < 0) {
            if (txq_head[0] != txq_tail[0] || txq_head[1] != txq_tail[1]) {   /* waiting on a rate limit */
                pthread_mutex_unlock(&mu);
                usleep(1000);
                pthread_mutex_lock(&mu);
            } else {
                pthread_cond_wait(&txq_cv, &mu);
            }
            continue;
        }
        struct txq_item *it = &txq[q][txq_tail[q]++ % TXQ_LEN];
        if (it->has_tag && it->env.time_ms && net_at_ns && (int32_t)(net_now_ms() - it->env.time_ms) > FRESH_MS) {
            st.expired++;         /* waited too long here: every car would drop it as a replay */
            continue;
        }
        /* stamp under the lock, then sign and send without it: signing a 1 KB bulk frame at
         * this low priority must not keep a safety send waiting for the lock */
        static struct txq_item cur;
        static uint8_t frame[RELAY_FRAME_MAX];
        cur = *it;
        stamp(&cur.env, !cur.has_tag);
        pthread_mutex_unlock(&mu);
        size_t n = seal(&cur.env, cur.payload, cur.has_tag ? cur.tag : NULL, frame);
        ssize_t w = write(radio_fd, frame, n);
        pthread_mutex_lock(&mu);
        if (w > 0 && cur.env.urgency < RELAY_NURGENCY) st.tx[cur.env.urgency]++;
        if (cur.env.urgency == RELAY_SAFETY && cur.env.hops == 0) {   /* one-queue mode only */
            uint32_t us = (uint32_t)((now_ns() - cur.queued_ns) / 1000);
            if (us > st.safety_tx_worst_us) st.safety_tx_worst_us = us;
        }
        if (q == 0) next_normal = now_ns() + 1000000000ull / (uint64_t)normal_per_s;
        if (q == 1) next_bulk = now_ns() + 1000000000ull / (uint64_t)bulk_per_s;
    }
    return NULL;
}

/* ---------- where are other cars? (no GPS) ---------- */

static struct neigh *neigh_find(uint32_t id, int create) {
    struct neigh *oldest = &neigh[0];
    for (int i = 0; i < MAX_NEIGH; i++) {
        if (neigh[i].id == id && id) return &neigh[i];
        if (neigh[i].seen_ns < oldest->seen_ns) oldest = &neigh[i];
    }
    if (!create) return NULL;
    memset(oldest, 0, sizeof *oldest);
    oldest->id = id;
    return oldest;
}

/* Pick the car directly ahead and rebuild the list of cars ahead. Caller holds mu. */
static void recompute_ahead(void) {
    uint64_t now = now_ns();
    struct neigh *best = NULL;
    float best_score = INFINITY;
    if (!isnan(gap_ahead)) {
        float expect = gap_ahead + car_len;                   /* front-to-front distance */
        for (int i = 0; i < MAX_NEIGH; i++) {
            struct neigh *n = &neigh[i];
            if (!n->id || now - n->seen_ns > NEIGH_FRESH_NS || isnan(n->gap_behind)) continue;
            float dg = fabsf(n->gap_behind - gap_ahead);     /* same gap, seen from both ends */
            if (dg > GAP_MATCH_M + 0.05f * gap_ahead) continue;
            int lists_me = 0;                                   /* it already has us ahead of it: */
            for (int k = 0; k < n->b.n; k++) lists_me |= n->b.ahead[k].id == my_id;
            if (lists_me) continue;                             /* so it is behind us */
            float d_radio = powf(10.0f, (float)((RSSI_AT_1M - n->rssi) / (10.0 * PATHLOSS_EXP)));
            if (d_radio > RSSI_DIST_RATIO * expect) continue;   /* too far away by radio */
            float score = dg / GAP_MATCH_M + fabsf(d_radio - expect) / expect;
            if (n->id == pred_id) score *= 0.5f;                /* prefer the current match */
            if (score < best_score) { best_score = score; best = n; }
        }
    }
    pred_id = best ? best->id : 0;
    nahead = 0;
    if (!best) return;
    uint32_t base = (uint32_t)((gap_ahead + car_len) * 10.0f);
    ahead[nahead++] = (struct relay_ahead){ best->id, base };
    for (int i = 0; i < best->b.n && nahead < RELAY_AHEAD_MAX; i++) {
        if (best->b.ahead[i].id == my_id) continue;
        ahead[nahead++] = (struct relay_ahead){ best->b.ahead[i].id, base + best->b.ahead[i].dist_dm };
    }
}

static int ahead_lookup(uint32_t id, uint32_t *dist, int *index) {
    for (int i = 0; i < nahead; i++)
        if (ahead[i].id == id) { *dist = ahead[i].dist_dm; *index = i; return 1; }
    return 0;
}

/* Is car `id` behind this car? True if a fresh neighbour lists us as ahead of it. */
/* Is `id` behind this car? Its own beacon lists the cars ahead of it: if this car is in
 * that list, it is behind, at the distance and with the cars in between that list gives. */
static int is_behind(uint32_t id, uint32_t *dist, int *idx) {
    struct neigh *n = neigh_find(id, 0);
    if (!n || now_ns() - n->seen_ns > NEIGH_FRESH_NS) return 0;
    for (int i = 0; i < n->b.n; i++)
        if (n->b.ahead[i].id == my_id) { *dist = n->b.ahead[i].dist_dm; *idx = i; return 1; }
    return 0;
}

static void locate(const struct relay_env *e, struct relay_in *in) {
    uint32_t d; int idx;
    in->where = RELAY_WHERE_UNKNOWN;
    in->dist_dm = RELAY_DIST_NONE;
    in->cars_between = RELAY_COUNT_NONE;
    if (ahead_lookup(e->origin, &d, &idx)) {
        in->where = RELAY_WHERE_AHEAD; in->dist_dm = d; in->cars_between = (uint8_t)idx;
    } else if (e->chain_dm != RELAY_CHAIN_NONE && ahead_lookup(e->sender, &d, &idx)) {
        /* originator beyond our list, but the relaying car ahead knows its distance */
        in->where = RELAY_WHERE_AHEAD; in->dist_dm = d + e->chain_dm;
        /* cars before the relaying car, the relaying car itself, and those it counted */
        if (e->chain_cars != RELAY_COUNT_NONE) in->cars_between = (uint8_t)(idx + 1 + e->chain_cars);
    } else if (is_behind(e->origin, &d, &idx)) {
        /* only the originator's own list counts: a car behind us passing a message on says
         * nothing about where it came from (it may be oncoming traffic, or far ahead) */
        in->where = RELAY_WHERE_BEHIND; in->dist_dm = d; in->cars_between = (uint8_t)idx;
    }
}

/* ---------- delivery to apps on this car ---------- */

static int subscribed(struct r_ocb *c, uint16_t type) {
    if (c->nsubs == 0) return type != RELAY_T_BEACON;
    for (int i = 0; i < c->nsubs; i++)
        if (type >= c->subs[i].lo && type <= c->subs[i].hi) return 1;
    return 0;
}

static int deliver(const struct relay_in *in, const void *payload) {   /* holds mu */
    int n = 0;
    for (struct r_ocb *c = clients; c; c = c->next) {
        if (!subscribed(c, in->env.type)) continue;
        if (c->head - c->tail >= CLIENT_RING) { c->tail++; c->dropped++; }
        struct slot *s = &c->ring[c->head++ % CLIENT_RING];
        s->in = *in;
        memcpy(s->payload, payload, in->env.len);
        n++;
    }
    if (n) st.delivered++;
    return n;
}

static int try_reply(rcvid_t rcvid, struct r_ocb *c, size_t nbytes) {      /* holds mu */
    if (c->head == c->tail) return 0;
    struct slot *s = &c->ring[c->tail++ % CLIENT_RING];
    size_t n = sizeof s->in + s->in.env.len;
    if (n > nbytes) n = nbytes;
    MsgReply(rcvid, n, s, n);
    return 1;
}

static int on_wake(message_context_t *ctp, int code, unsigned flags, void *handle) {
    pthread_mutex_lock(&mu);
    int j = 0;
    for (int i = 0; i < nwait; i++)
        if (!try_reply(waiters[i].rcvid, waiters[i].ocb, waiters[i].nbytes)) waiters[j++] = waiters[i];
    nwait = j;
    pthread_mutex_unlock(&mu);
    return 0;
}

/* ---------- receive ---------- */

/* The entry for (origin, id) if it is in the table; otherwise the entry to replace: the
 * oldest in its group of DUP_WAYS. A single-slot table overwrote live entries once app
 * traffic filled it, and a hazard whose entry was lost looked new again on its next copy:
 * delivered and relayed again, which overwrote another entry, and so on (a broadcast storm). */
static struct dup *dup_slot(uint32_t origin, uint32_t id) {
    uint32_t h = (origin * 2654435761u) ^ (id * 40503u);
    struct dup *g = &dups[(h % DUP_GROUPS) * DUP_WAYS], *old = g;
    for (int i = 0; i < DUP_WAYS; i++) {
        if (g[i].origin == origin && g[i].msg_id == id) return &g[i];
        if (g[i].t < old->t) old = &g[i];
    }
    return old;
}

static void *rx_thread(void *arg) {
    static struct car_radio_frame f;
    for (;;) {
        ssize_t n = read(radio_fd, &f, sizeof f);
        if (n <= 0) {
            if (n == 0) return NULL;                     /* radio closed: run over */
            if (errno == EINTR) continue;
            perror("relayd: read radio"); sleep(1); continue;
        }
        struct relay_env e;
        if (f.len < sizeof e) { st.rx_bad++; continue; }
        memcpy(&e, f.payload, sizeof e);
        if (e.magic != RELAY_MAGIC || e.version != RELAY_VERSION || sizeof e + e.len > f.len ||
            e.urgency >= RELAY_NURGENCY || (e.type <= RELAY_T_SAFETY_LAST) != (e.urgency == RELAY_SAFETY) ||
            e.hop_limit > RELAY_HOP_LIMIT_MAX || e.hops > e.hop_limit) {
            st.rx_bad++; continue;            /* malformed, or breaks the sending rules: no car sends it */
        }
        const uint8_t *payload = f.payload + sizeof e;
        const uint8_t *tag = NULL;
        uint64_t now = now_ns();
        pthread_mutex_lock(&mu);
        st.rx++;
        /* a copy of a message already taken in: drop it before any signature work (this
         * thread runs above the apps, so its time is theirs). Unverified, it changes nothing:
         * only the "position now known" update below needs it verified, so that one goes on. */
        {
            struct dup *d0 = dup_slot(e.origin, e.msg_id);
            if (d0->origin == e.origin && d0->msg_id == e.msg_id && (int64_t)(now - d0->t) < (int64_t)DUP_KEEP_NS &&
                (e.type == RELAY_T_BEACON || d0->where != RELAY_WHERE_UNKNOWN)) {
                st.dup++; pthread_mutex_unlock(&mu); continue;
            }
        }
        if (certs) {
            /* The checks cost about 0.1 ms of elliptic-curve maths: do them without the lock,
             * so an app's safety send never waits behind them. Only this thread uses the
             * certificate cache and the id table. */
            pthread_mutex_unlock(&mu);
            size_t base = sizeof e + e.len, hop_at = base + ORIGIN_BLOCK;
            unsigned want_flags = RELAY_ENV_SIGNED | RELAY_ENV_CERT | RELAY_ENV_HOPSIG;
            int relayed_copy = (e.flags & RELAY_ENV_HOPCERT) != 0, drop = 0;
            struct relay_cert oc, hc;
            void *okey = NULL, *hkey = NULL;
            uint8_t buf[3 + RELAY_FRAME_MAX];
            if ((e.flags & want_flags) != want_flags ||
                hop_at + RELAY_SIG_LEN + (relayed_copy ? RELAY_CERT_LEN : 0) > f.len) drop = 1;
            if (!drop) {
                memcpy(&oc, payload + e.len + RELAY_SIG_LEN, sizeof oc);
                int c = relay_cert_check(&ident, &oc, &okey);
                if (c == RELAY_CERT_OK && relayed_copy) {
                    memcpy(&hc, f.payload + hop_at + RELAY_SIG_LEN, sizeof hc);
                    c = relay_cert_check(&ident, &hc, &hkey);
                } else { hc = oc; hkey = okey; }      /* sent by its originator: one certificate */
                drop = c == RELAY_CERT_REVOKED ? 4 : c != RELAY_CERT_OK;
            }
            /* changed on the way? then: is it the originator's? */
            if (!drop && !relay_verify(hkey, buf, hop_bytes(f.payload, hop_at, buf), f.payload + hop_at)) drop = 2;
            if (!drop && !relay_verify(okey, buf, origin_bytes(&e, payload, buf), payload + e.len)) drop = 1;
            if (!drop && (!id_owner_ok(e.origin, oc.serial, now) || !id_owner_ok(e.sender, hc.serial, now))) drop = 3;
            uint32_t t_now = net_now_ms();
            if (!drop && t_now && e.time_ms &&
                ((int32_t)(t_now - e.time_ms) > FRESH_MS || (int32_t)(e.time_ms - t_now) > FRESH_MS)) drop = 5;
            pthread_mutex_lock(&mu);
            if (drop) {
                if (drop == 1) st.bad_sig++; else if (drop == 2) st.tampered++; else if (drop == 3) st.id_clash++;
                else if (drop == 4) st.revoked++; else st.stale++;
                pthread_mutex_unlock(&mu); continue;
            }
            tag = payload + e.len;
        } else if (keylen) {
            uint8_t want[RELAY_TAG_LEN];
            if (!(e.flags & RELAY_ENV_SIGNED) || sizeof e + e.len + RELAY_TAG_LEN > f.len) {
                st.bad_sig++; pthread_mutex_unlock(&mu); continue;
            }
            tag = payload + e.len;
            if (hop_tags()) {                            /* changed on the way? */
                size_t at = sizeof e + e.len + RELAY_TAG_LEN;
                if (!(e.flags & RELAY_ENV_HOPSIG) || at + RELAY_TAG_LEN > f.len) {
                    st.tampered++; pthread_mutex_unlock(&mu); continue;
                }
                make_hop_tag(f.payload, at, want);
                if (memcmp(want, f.payload + at, RELAY_TAG_LEN) != 0) {
                    st.tampered++; pthread_mutex_unlock(&mu); continue;
                }
            }
            make_tag(&e, payload, want);
            if (memcmp(want, tag, RELAY_TAG_LEN) != 0) { st.bad_sig++; pthread_mutex_unlock(&mu); continue; }
            uint32_t t_now = net_now_ms();               /* genuine but old (a replay), or dated
                                                            in the future (made ahead to replay later) */
            if (t_now && e.time_ms && ((int32_t)(t_now - e.time_ms) > FRESH_MS || (int32_t)(e.time_ms - t_now) > FRESH_MS)) {
                st.stale++; pthread_mutex_unlock(&mu); continue;
            }
        }
        if (e.sender == my_id || e.origin == my_id) { pthread_mutex_unlock(&mu); continue; }

        struct dup *d = dup_slot(e.origin, e.msg_id);
        int fresh_dup = d->origin == e.origin && d->msg_id == e.msg_id && (int64_t)(now - d->t) < (int64_t)DUP_KEEP_NS;
        if (e.type == RELAY_T_BEACON) {
            /* beacons are never relayed: a second copy, or one claiming to be relayed, was
             * re-sent by someone else (from elsewhere, with a different signal strength) */
            if (fresh_dup || e.hops || e.sender != e.origin) { st.dup++; pthread_mutex_unlock(&mu); continue; }
            *d = (struct dup){ e.origin, e.msg_id, now, RELAY_WHERE_UNKNOWN };
            struct neigh *nb = neigh_find(e.sender, 1);
            nb->seen_ns = now;
            nb->gap_ahead = from_dm(e.gap_ahead_dm);
            nb->gap_behind = from_dm(e.gap_behind_dm);
            nb->speed = e.speed_cms / 100.0f;
            nb->rssi = f.rssi_dbm;
            memset(&nb->b, 0, sizeof nb->b);
            memcpy(&nb->b, payload, e.len < sizeof nb->b ? e.len : sizeof nb->b);
            if (nb->b.n > RELAY_AHEAD_MAX) nb->b.n = RELAY_AHEAD_MAX;
            recompute_ahead();
        }

        struct relay_in in = { .env = e, .rssi_dbm = f.rssi_dbm, .rx_mono_ns = f.rx_mono_ns };
        locate(&e, &in);
        int wake = 0;
        if (e.type == RELAY_T_BEACON) {
            wake = deliver(&in, payload);                 /* only to apps that asked for beacons */
        } else if (fresh_dup) {
            st.dup++;
            if (d->where == RELAY_WHERE_UNKNOWN && in.where != RELAY_WHERE_UNKNOWN) {
                in.flags |= RELAY_IN_UPDATE;              /* position now known: tell apps again */
                d->where = in.where;
                wake = deliver(&in, payload);
            }
        } else {
            *d = (struct dup){ e.origin, e.msg_id, now, in.where };
            wake = deliver(&in, payload);
            if (e.hops < e.hop_limit) {
                struct relay_env r = e;
                r.hops++;
                r.age_us += (uint32_t)((now_ns() - f.rx_mono_ns) / 1000);
                r.chain_dm = in.dist_dm == RELAY_DIST_NONE ? RELAY_CHAIN_NONE
                           : (uint16_t)fminf(in.dist_dm, RELAY_CHAIN_NONE - 1);
                r.chain_cars = in.cars_between;
                if (e.urgency == RELAY_SAFETY && !(mode & RELAY_MODE_ONE_QUEUE)) {
                    transmit_tagged(&r, payload, tag);    /* now, at this thread's high priority */
                    uint32_t us = (uint32_t)((now_ns() - f.rx_mono_ns) / 1000);
                    if (us > st.relay_worst_us) st.relay_worst_us = us;
                } else {
                    txq_put(e.urgency, &r, payload, tag);
                }
                st.relayed++;
            } else {
                st.hop_limited++;
            }
        }
        pthread_mutex_unlock(&mu);
        if (wake) MsgSendPulse(wake_coid, -1, wake_code, 0);
    }
    return NULL;
}

/* ---------- own sensing, beacons, id rotation ---------- */

static int rotate_s = 60;
/* The id is kept across a restart of relayd (relay_guard restarts it within milliseconds),
 * and not changed while this car has a safety warning out: a car that warned must be able
 * to end that warning under the same id (HAZARD_OVER), and only it can. The file is
 * root's alone (0600), so a car maker's app can't read or set it. */
#define ID_FILE      "/dev/shmem/relayd.id"
#define ID_HOLD_NS   5000000000ull       /* no new id within 5 s of this car's own safety send */
static uint64_t next_rotate, last_own_safety_ns;
struct id_rec { uint32_t id; uint64_t until; };
static void id_save(void) {
    int fd = open(ID_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd == -1) return;
    struct id_rec r = { my_id, next_rotate };
    if (write(fd, &r, sizeof r) != (ssize_t)sizeof r) { /* next start just takes a new id */ }
    close(fd);
}
static void id_load_or_new(void) {
    struct id_rec r = { 0, 0 };
    int fd = open(ID_FILE, O_RDONLY);
    uint64_t now = now_ns(), span = (uint64_t)rotate_s * 1000000000ull;
    int ok = fd != -1 && read(fd, &r, sizeof r) == (ssize_t)sizeof r && r.id != 0 &&
             r.until > now && r.until - now <= span + ID_HOLD_NS;
    if (fd != -1) close(fd);
    if (ok) { my_id = r.id; next_rotate = r.until; }
    else { my_id = rand_id(); next_rotate = now + span; id_save(); }
}

static void *sense_thread(void *arg) {
    int fs = open(CAR_DEV_SENSE, O_RDONLY), fl = open(CAR_DEV_LIDAR, O_RDONLY);
    if (fs == -1 || fl == -1) { perror("relayd: open vehicle devices"); exit(1); }
    static struct car_lidar l;
    struct car_sense s;
    uint32_t last_scan = 0, ticks = 0;
    for (;;) {
        ssize_t n = read(fs, &s, sizeof s);
        if (n == -1 && errno == EINTR) continue;
        /* end of file, or carlink already gone (an error): the run is over either way.
         * Never retry a failing read here: at this thread's priority a tight retry loop
         * would starve everything below it on the car, including the network and SSH. */
        if (n <= 0) {                                    /* run over */
            pthread_mutex_lock(&mu);
            printf("relayd: run over. rx %u (bad %u), duplicates dropped %u, delivered %u, relayed %u, "
                   "sent safety %u normal %u bulk %u, safety send worst %u us, relay worst %u us, "
                   "id rotations %u, bad signatures %u, changed on the way %u, replays %u, revoked %u, id clashes %u, expired before relaying %u, safety refused %u, mode 0x%x\n", st.rx, st.rx_bad, st.dup,
                   st.delivered, st.relayed, st.tx[0], st.tx[1], st.tx[2], st.safety_tx_worst_us, st.relay_worst_us,
                   st.id_rotations, st.bad_sig, st.tampered, st.stale, st.revoked, st.id_clash, st.expired, st.denied, mode);
            fflush(stdout);
            pthread_mutex_unlock(&mu);
            sleep(1);                                    /* let apps read final stats */
            exit(0);
        }
        if (n != sizeof s) continue;
        if (s.scan_seq != last_scan && read(fl, &l, sizeof l) > 0) last_scan = l.scan_seq;
        pthread_mutex_lock(&mu);
        net_ns = s.t_ns;
        net_at_ns = s.rx_mono_ns;
        my_speed = s.speed;
        sight_m = s.lidar_max_cm / 100.0f;      /* how far this car's lidar sees right now */
        car_len = s.car_length_cm / 100.0f;
        if (l.beams) {
            /* a fog dropout on one scan should not erase a car that was there 50 ms ago */
            static uint64_t ahead_t, behind_t;
            float ga = car_lidar_gap(&l, 0, car_len), gb = car_lidar_gap(&l, l.beams / 2, car_len);
            uint64_t now = now_ns();
            if (!isnan(ga)) { gap_ahead = ga; ahead_t = now; }
            else if (now - ahead_t > GAP_HOLD_NS) gap_ahead = NAN;
            if (!isnan(gb)) { gap_behind = gb; behind_t = now; }
            else if (now - behind_t > GAP_HOLD_NS) gap_behind = NAN;
        }
        if (now_ns() >= next_rotate && now_ns() - last_own_safety_ns > ID_HOLD_NS) {
            my_id = rand_id();                    /* new pseudonym: harder to track a car */
            msg_ctr = (uint32_t)random();         /* a continuing counter would link old and new id */
            st.id_rotations++;
            next_rotate = now_ns() + (uint64_t)rotate_s * 1000000000ull;
            id_save();
        }
        if (++ticks % BEACON_EVERY_TICKS == 0) {
            recompute_ahead();
            struct relay_beacon b = { .n = (uint8_t)nahead, .sensors = RELAY_HAS_LIDAR, .sight_m = (uint16_t)sight_m };
            memcpy(b.ahead, ahead, nahead * sizeof ahead[0]);
            struct relay_env e = {
                .magic = RELAY_MAGIC, .version = RELAY_VERSION, .urgency = RELAY_NORMAL,
                .type = RELAY_T_BEACON, .origin = my_id, .msg_id = ++msg_ctr, .hop_limit = 0,
                .len = (uint16_t)(4 + nahead * sizeof ahead[0]), .chain_dm = 0,
            };
            transmit(&e, &b);          /* directly: no app traffic can hold up "where I am" */
            if (verbose && ticks % 100 == 0) {
                printf("relayd %08x: v=%.1f gap ahead %.1f behind %.1f, pred %08x, %d ahead:",
                       my_id, my_speed, gap_ahead, gap_behind, pred_id, nahead);
                for (int i = 0; i < nahead; i++) printf(" %08x@%.1fm", ahead[i].id, ahead[i].dist_dm / 10.0);
                printf("\n");
                fflush(stdout);
            }
        }
        pthread_mutex_unlock(&mu);
    }
    return NULL;
}

/* ---------- /dev/relay ---------- */

static int io_read(resmgr_context_t *ctp, io_read_t *msg, struct r_ocb *c) {
    int nonblock = 0;
    int r = iofunc_read_verify(ctp, msg, &c->o, &nonblock);
    if (r != EOK) return r;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    pthread_mutex_lock(&mu);
    if (try_reply(ctp->rcvid, c, msg->i.nbytes)) { pthread_mutex_unlock(&mu); return _RESMGR_NOREPLY; }
    if (nonblock) { pthread_mutex_unlock(&mu); return EAGAIN; }
    if (nwait == MAX_WAIT) { pthread_mutex_unlock(&mu); return EBUSY; }
    waiters[nwait++] = (struct waiter){ ctp->rcvid, c, msg->i.nbytes };
    pthread_mutex_unlock(&mu);
    return _RESMGR_NOREPLY;
}

/* Does this app hold the QNX ability "relay/safety"? Asked of the kernel once per open,
 * then remembered, so safety sends stay fast. */
static int may_send_safety(resmgr_context_t *ctp, struct r_ocb *c) {
    if (c->safety_ok < 0) {
        struct _client_able able = { .ability = (uint32_t)safety_ability };
        struct _client_info *info = NULL;
        int ok = safety_ability >= 0 &&
                 iofunc_client_info_able(ctp, 0, &info, 0, &able, 1) == EOK &&
                 !(info->flags & _NTO_CI_UNABLE);
        if (info) iofunc_client_info_ext_free(&info);
        c->safety_ok = ok;
    }
    return c->safety_ok;
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, struct r_ocb *c) {
    int r = iofunc_write_verify(ctp, msg, &c->o, NULL);
    if (r != EOK) return r;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    uint64_t t0 = now_ns();
    size_t n = _IO_WRITE_GET_NBYTES(msg);
    struct { struct relay_out h; uint8_t payload[RELAY_MAX_PAYLOAD]; } w;
    if (n < sizeof w.h || n > sizeof w) return EINVAL;
    if (resmgr_msgget(ctp, &w, n, sizeof msg->i) != (ssize_t)n) return EFAULT;
    if (w.h.len != n - sizeof w.h || w.h.urgency >= RELAY_NURGENCY || w.h.hop_limit > RELAY_HOP_LIMIT_MAX) return EINVAL;
    if (w.h.type == RELAY_T_BEACON) return EPERM;            /* beacons are relayd's own */
    if ((w.h.type <= RELAY_T_SAFETY_LAST) != (w.h.urgency == RELAY_SAFETY)) return EINVAL;
    if (w.h.urgency == RELAY_SAFETY && !may_send_safety(ctp, c)) {
        pthread_mutex_lock(&mu); st.denied++; pthread_mutex_unlock(&mu);
        return EPERM;
    }

    pthread_mutex_lock(&mu);
    struct relay_env e = {
        .magic = RELAY_MAGIC, .version = RELAY_VERSION, .urgency = w.h.urgency,
        .type = w.h.type, .maker = w.h.maker, .origin = my_id, .msg_id = ++msg_ctr,
        .hop_limit = w.h.hop_limit, .len = w.h.len, .chain_dm = 0, .chain_cars = 0,
    };
    *dup_slot(e.origin, e.msg_id) = (struct dup){ e.origin, e.msg_id, t0, RELAY_WHERE_AHEAD };
    if (e.urgency == RELAY_SAFETY) last_own_safety_ns = t0;
    int err = EOK;
    if (e.urgency == RELAY_SAFETY && !(mode & RELAY_MODE_ONE_QUEUE)) {
        transmit(&e, w.payload);                               /* at the writer's priority */
        uint32_t us = (uint32_t)((now_ns() - t0) / 1000);
        if (us > st.safety_tx_worst_us) st.safety_tx_worst_us = us;
    } else if (txq_put(e.urgency, &e, w.payload, NULL) != 0) {
        err = EAGAIN;
    }
    pthread_mutex_unlock(&mu);
    if (err != EOK) return err;
    _IO_SET_WRITE_NBYTES(ctp, n);
    return EOK;
}

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, struct r_ocb *c) {
    int r = iofunc_devctl_default(ctp, msg, &c->o);
    if (r != _RESMGR_DEFAULT) return r;
    void *data = _DEVCTL_DATA(msg->i);
    int nbytes = 0;
    pthread_mutex_lock(&mu);
    switch (msg->i.dcmd) {
    case RELAY_DCMD_SUBSCRIBE:
        if (c->nsubs == MAX_SUBS) { pthread_mutex_unlock(&mu); return ENOSPC; }
        c->subs[c->nsubs++] = *(struct relay_sub *)data;
        break;
    case RELAY_DCMD_CLEAR_SUBS:
        c->nsubs = 0;
        break;
    case RELAY_DCMD_STATS:
        st.mode = mode;
        *(struct relay_stats *)data = st;
        nbytes = sizeof st;
        break;
    default:
        pthread_mutex_unlock(&mu);
        return ENOSYS;
    }
    pthread_mutex_unlock(&mu);
    memset(&msg->o, 0, sizeof msg->o);
    msg->o.nbytes = nbytes;
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o + nbytes);
}

static int io_unblock(resmgr_context_t *ctp, io_pulse_t *msg, struct r_ocb *c) {
    /* the kernel's unblock pulse carries the rcvid of the client that gave up waiting */
    rcvid_t who = msg ? (rcvid_t)msg->value.sival_long : ctp->rcvid;
    pthread_mutex_lock(&mu);
    for (int i = 0; i < nwait; i++)
        if (waiters[i].rcvid == who || waiters[i].rcvid == ctp->rcvid) {
            rcvid_t id = waiters[i].rcvid;
            waiters[i] = waiters[--nwait];
            MsgError(id, EINTR);
            break;
        }
    pthread_mutex_unlock(&mu);
    return _RESMGR_NOREPLY;
}

static IOFUNC_OCB_T *ocb_calloc(resmgr_context_t *ctp, IOFUNC_ATTR_T *attr) {
    struct r_ocb *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->safety_ok = -1;
    pthread_mutex_lock(&mu);
    c->next = clients;
    clients = c;
    pthread_mutex_unlock(&mu);
    return c;
}

static void ocb_free(IOFUNC_OCB_T *c) {
    pthread_mutex_lock(&mu);
    for (struct r_ocb **p = &clients; *p; p = &(*p)->next)
        if (*p == c) { *p = c->next; break; }
    for (int i = 0; i < nwait; i++)
        if (waiters[i].ocb == c) waiters[i--] = waiters[--nwait];
    pthread_mutex_unlock(&mu);
    free(c);
}

static void start_thread(void *(*fn)(void *), int prio, const char *name) {
    pthread_attr_t ta;
    pthread_attr_init(&ta);
    pthread_attr_setinheritsched(&ta, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&ta, SCHED_FIFO);
    struct sched_param sp = { .sched_priority = prio };
    pthread_attr_setschedparam(&ta, &sp);
    pthread_t t;
    if (pthread_create(&t, &ta, fn, NULL) != 0) { perror(name); exit(1); }
    pthread_setname_np(t, name);
}

int main(int argc, char **argv) {
    int opt;
    while ((opt = getopt(argc, argv, "r:m:b:k:c:IOnv")) != -1) {
        if (opt == 'r') rotate_s = atoi(optarg);
        else if (opt == 'b') { bulk_per_s = atoi(optarg); if (bulk_per_s < 1) bulk_per_s = 1; }
        else if (opt == 'm') { normal_per_s = atoi(optarg); if (normal_per_s < 1) normal_per_s = 1; }
        else if (opt == 'v') verbose = 1;
        else if (opt == 'I') mode |= RELAY_MODE_NO_INHERIT;
        else if (opt == 'n') mode |= RELAY_MODE_ONE_QUEUE;
        else if (opt == 'O') mode |= RELAY_MODE_ORIGIN_ONLY;
        else if (opt == 'k') {
            FILE *kf = fopen(optarg, "rb");
            if (!kf || (keylen = (unsigned)fread(key, 1, sizeof key, kf)) < 16) {
                fprintf(stderr, "relayd: key file %s missing or shorter than 16 bytes\n", optarg); return 1;
            }
            fclose(kf);
            mode |= RELAY_MODE_SIGNED;
        }
        else if (opt == 'c') {
            char why[300];
            if (relay_identity_load(&ident, optarg, why, sizeof why) != 0) { fprintf(stderr, "relayd: %s\n", why); return 1; }
            certs = 1;
            mode |= RELAY_MODE_SIGNED | RELAY_MODE_CERTS;
        }
        else { fprintf(stderr, "usage: relayd [-r ROTATE_S] [-m NORMAL_PER_S] [-b BULK_PER_S] [-k KEYFILE | -c CERTDIR] [-O] [-I] [-n] [-v]\n"); return 1; }
    }
    /* The dispatch thread's own (base) priority: 21, just above every app (the kernel caps
     * ordinary users at 20, procnto -P 21). Serving a request, it runs at the requester's
     * priority if that is higher (priority inheritance). No relayd thread sits below the
     * apps: a thread there can be starved by a busy app, and a process is only gone when
     * all its threads have run to their end, so a crashed relayd stayed half-dead for 7.7 s
     * with the driver waiting on it. Experiment -I: inheritance off AND the classic low base
     * priority 10, the design inheritance exists to rescue. */
    struct sched_param mp = { .sched_priority = (mode & RELAY_MODE_NO_INHERIT) ? 10 : 21 };
    pthread_setschedparam(pthread_self(), SCHED_RR, &mp);
    srandom((unsigned)(ClockCycles() ^ (uint64_t)getpid() << 16));
    id_load_or_new();
    /* who may send safety messages: a QNX custom ability, granted to root by default */
    safety_ability = procmgr_ability_create(RELAY_SAFETY_ABILITY, PROCMGR_ADN_ROOT);
    if (safety_ability < 0) fprintf(stderr, "relayd: cannot create ability %s: %s (safety sends refused)\n",
                                    RELAY_SAFETY_ABILITY, strerror(-safety_ability));
    radio_fd = open(CAR_DEV_RADIO, O_RDWR);
    if (radio_fd == -1) { perror("relayd: open " CAR_DEV_RADIO); return 1; }

    unsigned chflags = _NTO_CHF_DISCONNECT | _NTO_CHF_UNBLOCK;
    if (mode & RELAY_MODE_NO_INHERIT) chflags |= _NTO_CHF_FIXED_PRIORITY;   /* experiment only */
    int chid = ChannelCreate(chflags);
    dispatch_t *dpp = chid == -1 ? NULL : dispatch_create_channel(chid, DISPATCH_FLAG_NOLOCK);
    if (!dpp) { perror("relayd: channel"); return 1; }
    static resmgr_connect_funcs_t cf;
    static resmgr_io_funcs_t iof;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
    iof.read = io_read;
    iof.write = io_write;
    iof.devctl = io_devctl;
    iof.unblock = io_unblock;
    static iofunc_funcs_t ocb_funcs = { .nfuncs = _IOFUNC_NFUNCS, .ocb_calloc = ocb_calloc, .ocb_free = ocb_free };
    static iofunc_mount_t mount = { .funcs = &ocb_funcs };
    static struct r_attr attr;
    iofunc_attr_init(&attr.a, S_IFCHR | 0666, NULL, NULL);
    attr.a.mount = &mount;
    resmgr_attr_t rattr = { .nparts_max = 2, .msg_max_size = 2048 };
    if (resmgr_attach(dpp, &rattr, RELAY_DEV, _FTYPE_ANY, 0, &cf, &iof, &attr) == -1) {
        perror("relayd: attach " RELAY_DEV); return 1;
    }
    wake_code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_wake, NULL);
    wake_coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
    if (wake_code == -1 || wake_coid == -1) { perror("relayd: pulse setup"); return 1; }

    start_thread(rx_thread, 45, "relay-rx");
    start_thread(sense_thread, 25, "relay-sense");
    /* A signal sent to relayd (kill, slay, a crash signal from outside) goes to any thread
     * that doesn't block it, and relayd only finishes dying once that thread has run. So
     * only the two highest-priority threads (radio 45, sensing 25) take signals. */
    sigset_t all;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, NULL);                    /* this thread and the txq thread */
    start_thread(tx_thread, 22, "relay-txq");
    printf("relayd: %s up, id %08x (rotates every %d s)%s%s%s\n", RELAY_DEV, my_id, rotate_s,
           certs ? ", per-vehicle certificates on (ECDSA P-256 signatures)" : keylen ? (mode & RELAY_MODE_ORIGIN_ONLY ? ", signing on (EXPERIMENT: originator tag only)" : ", signing on (originator + hop tags)") : "", mode & RELAY_MODE_NO_INHERIT ? ", EXPERIMENT: priority inheritance OFF" : "",
           mode & RELAY_MODE_ONE_QUEUE ? ", EXPERIMENT: one queue" : "");
    fflush(stdout);

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        if (!(ctp = dispatch_block(ctp))) { perror("dispatch_block"); return 1; }
        dispatch_handler(ctp);
    }
}
