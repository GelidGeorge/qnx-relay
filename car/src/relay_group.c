/* Private groups on Relay (pairing, convoys, radar). See include/relay_group.h. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include "relay_group.h"

enum { F_HELLO = 1, F_KEY = 2, F_DATA = 3 };
#define HELLO_TAG   8
#define GCM_TAG     16
#define HELLO_LEN   (1 + 32 + HELLO_TAG)
#define KEY_LEN     (1 + 8 + 32 + GCM_TAG)
#define DATA_HEAD   (1 + 8)
#define JOIN_FAST_S 5.0          /* HELLO every 0.5 s for this long, then every 2 s */
#define KEY_GAP_S   0.4          /* at most one KEY to a member in this time */
#define STALE_S     10.0         /* a member silent this long may be replaced when the table is full */

struct member {
    int used;
    uint8_t pub[32];             /* its X25519 public key (new each time its app starts) */
    uint8_t link[32];            /* key the two of us share */
    uint8_t peer_role;           /* 0 or 1: which side of the link it is (nonce prefix) */
    uint64_t link_tx, link_rx;   /* KEY counters, each direction */
    uint8_t skey[32];            /* its sending key */
    int have_skey;
    uint64_t rx_ctr, rx_mask;    /* highest DATA counter accepted from it, and which of the 64
                                    before it were (messages take different paths and overtake) */
    double key_sent_t, seen_t;
    struct relay_group_status st;
    uint8_t where, cars_between; int8_t rssi; uint32_t dist_dm;
    uint32_t msgs;
};

struct relay_group {
    relay_group_tx_fn tx; void *ctx;
    relay_t *r;
    uint8_t ck[32];              /* from the code: proves membership, mixed into every link key */
    EVP_PKEY *priv; uint8_t pub[32];
    uint8_t skey[32]; uint64_t tx_ctr;
    char name[RELAY_GROUP_NAME];
    struct member m[RELAY_GROUP_MAX];
    int open; double t0, hello_t, status_t; int started;
    struct relay_group_stats st;
};

/* ---- crypto helpers (OpenSSL 3 libcrypto, part of the QNX SDP) ---- */
static void hmac(const uint8_t *key, size_t kl, const void *a, size_t al, const void *b, size_t bl, uint8_t out[32]) {
    uint8_t buf[160];                       /* inputs here are at most 64 + 32 bytes */
    unsigned n = 32;
    memcpy(buf, a, al);
    if (bl) memcpy(buf + al, b, bl);
    HMAC(EVP_sha256(), key, (int)kl, buf, al + bl, out, &n);
}

/* AES-256-GCM. nonce: 4 bytes of prefix + the 8-byte counter. Returns 0, or -1 (tag wrong). */
static int gcm(int enc, const uint8_t key[32], uint32_t prefix, uint64_t ctr, uint8_t aad,
               const uint8_t *in, size_t n, uint8_t *out, uint8_t tag[GCM_TAG]) {
    uint8_t nonce[12];
    memcpy(nonce, &prefix, 4); memcpy(nonce + 4, &ctr, 8);
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int len = 0, ok = c != NULL;
    ok = ok && EVP_CipherInit_ex(c, EVP_aes_256_gcm(), NULL, key, nonce, enc);
    ok = ok && EVP_CipherUpdate(c, NULL, &len, &aad, 1);
    ok = ok && EVP_CipherUpdate(c, out, &len, in, (int)n);
    if (ok && !enc) ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, GCM_TAG, tag);
    ok = ok && EVP_CipherFinal_ex(c, out + len, &len);
    if (ok && enc) ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, GCM_TAG, tag);
    EVP_CIPHER_CTX_free(c);
    return ok ? 0 : -1;
}

/* The key two members share: X25519 of their fresh keys, then HKDF-SHA256 with both public
 * keys as salt and the code's key mixed in, so only cars that know the code get it. */
static int link_key(const relay_group_t *g, const uint8_t peer_pub[32], uint8_t out[32]) {
    uint8_t shared[32], salt[64], prk[32], ikm[64];
    size_t sl = sizeof shared;
    EVP_PKEY *peer = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, NULL, peer_pub, 32);
    EVP_PKEY_CTX *c = peer ? EVP_PKEY_CTX_new(g->priv, NULL) : NULL;
    int ok = c && EVP_PKEY_derive_init(c) > 0 && EVP_PKEY_derive_set_peer(c, peer) > 0 &&
             EVP_PKEY_derive(c, shared, &sl) > 0 && sl == 32;
    EVP_PKEY_CTX_free(c); EVP_PKEY_free(peer);
    if (!ok) return -1;
    int me_first = memcmp(g->pub, peer_pub, 32) < 0;
    memcpy(salt, me_first ? g->pub : peer_pub, 32);
    memcpy(salt + 32, me_first ? peer_pub : g->pub, 32);
    memcpy(ikm, shared, 32); memcpy(ikm + 32, g->ck, 32);
    hmac(salt, sizeof salt, ikm, sizeof ikm, NULL, 0, prk);              /* extract */
    hmac(prk, 32, "relay-group-link-v1\x01", 20, NULL, 0, out);          /* expand, one block */
    return 0;
}

void relay_group_make_code(char out[20]) {
    static const char abc[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";            /* 32 symbols, 5 bits each */
    uint8_t rnd[16];
    RAND_bytes(rnd, sizeof rnd);
    for (int i = 0, k = 0; i < 19; i++) out[i] = (i % 5 == 4) ? '-' : abc[rnd[k++] & 31];
    out[19] = 0;
}

static int relay_tx(void *ctx, const void *frame, size_t len) {
    return relay_send(ctx, RELAY_T_PRIVATE, RELAY_MAKER_NONE, RELAY_NORMAL, RELAY_GROUP_HOPS, frame, len);
}

relay_group_t *relay_group_open_with(relay_group_tx_fn tx, void *ctx, const char *code, const char *name) {
    relay_group_t *g = calloc(1, sizeof *g);
    if (!g) return NULL;
    g->tx = tx; g->ctx = ctx; g->open = 1;
    hmac((const uint8_t *)"relay-group-code-v1", 19, code, strlen(code), NULL, 0, g->ck);
    size_t pl = 32;
    g->priv = EVP_PKEY_Q_keygen(NULL, NULL, "X25519");
    if (!g->priv || EVP_PKEY_get_raw_public_key(g->priv, g->pub, &pl) <= 0 || RAND_bytes(g->skey, 32) != 1) {
        relay_group_close(g); errno = EIO; return NULL;
    }
    strncpy(g->name, name ? name : "", RELAY_GROUP_NAME);
    return g;
}

relay_group_t *relay_group_open(relay_t *r, const char *code, const char *name) {
    relay_group_t *g = relay_group_open_with(relay_tx, r, code, name);
    if (g) g->r = r;
    return g;
}

void relay_group_close(relay_group_t *g) {
    if (!g) return;
    EVP_PKEY_free(g->priv);
    OPENSSL_cleanse(g, sizeof *g);
    free(g);
}

void relay_group_seal(relay_group_t *g) { g->open = 0; }

static void send_hello(relay_group_t *g) {
    uint8_t f[HELLO_LEN], tag[32];
    f[0] = F_HELLO; memcpy(f + 1, g->pub, 32);
    hmac(g->ck, 32, "hello", 5, g->pub, 32, tag);
    memcpy(f + 33, tag, HELLO_TAG);
    if (g->tx(g->ctx, f, sizeof f) == 0) g->st.hellos_tx++;
}

static void send_key(relay_group_t *g, struct member *p, double now) {
    uint8_t f[KEY_LEN];
    uint64_t ctr = ++p->link_tx;
    f[0] = F_KEY; memcpy(f + 1, &ctr, 8);
    if (gcm(1, p->link, (uint32_t)!p->peer_role, ctr, F_KEY, g->skey, 32, f + 9, f + 41) != 0) return;
    if (g->tx(g->ctx, f, sizeof f) == 0) g->st.keys_tx++;
    p->key_sent_t = now;
}

int relay_group_send(relay_group_t *g, uint16_t kind, const void *data, size_t len) {
    if (len > RELAY_GROUP_DATA_MAX) { errno = EMSGSIZE; return -1; }
    uint8_t plain[2 + RELAY_GROUP_DATA_MAX], f[DATA_HEAD + 2 + RELAY_GROUP_DATA_MAX + GCM_TAG];
    uint64_t ctr = ++g->tx_ctr;
    memcpy(plain, &kind, 2);
    if (len) memcpy(plain + 2, data, len);
    f[0] = F_DATA; memcpy(f + 1, &ctr, 8);
    if (gcm(1, g->skey, 0, ctr, F_DATA, plain, len + 2, f + DATA_HEAD, f + DATA_HEAD + len + 2) != 0) { errno = EIO; return -1; }
    if (g->tx(g->ctx, f, DATA_HEAD + len + 2 + GCM_TAG) != 0) return -1;
    g->st.data_tx++;
    return 0;
}

void relay_group_tick(relay_group_t *g, double now, float speed_ms, uint8_t lane, uint8_t flags) {
    if (!g->started) { g->started = 1; g->t0 = now; g->hello_t = g->status_t = -1e9; }
    if (g->open && now - g->hello_t >= (now - g->t0 < JOIN_FAST_S ? 0.5 : 2.0)) {
        send_hello(g);
        g->hello_t = now;
    }
    int any = 0;
    for (int i = 0; i < RELAY_GROUP_MAX; i++) any |= g->m[i].used;
    if (any && now - g->status_t >= 1.0) {
        struct relay_group_status s = { .speed_cms = (uint16_t)(speed_ms * 100), .lane = lane, .flags = flags };
        memcpy(s.name, g->name, RELAY_GROUP_NAME);
        relay_group_send(g, RELAY_GM_STATUS, &s, sizeof s);
        g->status_t = now;
    }
}

static struct member *by_pub(relay_group_t *g, const uint8_t pub[32]) {
    for (int i = 0; i < RELAY_GROUP_MAX; i++)
        if (g->m[i].used && !memcmp(g->m[i].pub, pub, 32)) return &g->m[i];
    return NULL;
}

static struct member *add_member(relay_group_t *g, const uint8_t pub[32], double now) {
    struct member *p = NULL;
    for (int i = 0; i < RELAY_GROUP_MAX && !p; i++) if (!g->m[i].used) p = &g->m[i];
    if (!p) {                                 /* full: replace the longest-silent member, if stale */
        for (int i = 0; i < RELAY_GROUP_MAX; i++) if (!p || g->m[i].seen_t < p->seen_t) p = &g->m[i];
        if (now - p->seen_t < STALE_S) return NULL;
    }
    memset(p, 0, sizeof *p);
    if (link_key(g, pub, p->link) != 0) return NULL;
    p->used = 1; memcpy(p->pub, pub, 32);
    p->peer_role = memcmp(pub, g->pub, 32) < 0 ? 0 : 1;
    p->seen_t = now; p->key_sent_t = -1e9;
    p->where = RELAY_WHERE_UNKNOWN; p->dist_dm = RELAY_DIST_NONE;
    return p;
}

/* Replay check with a window, as IPsec does: a counter is accepted once, if it is newer
 * than anything seen or among the last 64 and not seen yet. */
static int fresh(struct member *p, uint64_t ctr) {
    if (ctr > p->rx_ctr) {
        uint64_t d = ctr - p->rx_ctr;
        p->rx_mask = d >= 64 ? 0 : (p->rx_mask << d) | (1ull << (d - 1));
        p->rx_ctr = ctr;
        return 1;
    }
    uint64_t back = p->rx_ctr - ctr;                 /* 0 = the newest itself */
    if (back == 0 || back > 64 || (p->rx_mask >> (back - 1)) & 1) return 0;
    p->rx_mask |= 1ull << (back - 1);
    return 1;
}

int relay_group_take_frame(relay_group_t *g, const void *frame, size_t n, const struct relay_in *in,
                           double now, uint16_t *kind, void *data, size_t *len, int *from) {
    const uint8_t *f = frame;
    if (n < 1) return 1;
    g->st.seen++;
    if (f[0] == F_HELLO && n == HELLO_LEN) {
        uint8_t tag[32];
        hmac(g->ck, 32, "hello", 5, f + 1, 32, tag);
        if (CRYPTO_memcmp(tag, f + 33, HELLO_TAG) != 0) { g->st.bad_hello++; return 1; }
        if (!memcmp(f + 1, g->pub, 32)) return 1;                 /* my own, echoed */
        struct member *p = by_pub(g, f + 1);
        if (!p) p = add_member(g, f + 1, now);
        /* it is still announcing, so it may not have my sending key yet */
        if (p && now - p->key_sent_t >= KEY_GAP_S) send_key(g, p, now);
        return 1;
    }
    if (f[0] == F_KEY && n == KEY_LEN) {
        uint64_t ctr; uint8_t sk[32], tag[GCM_TAG];
        memcpy(&ctr, f + 1, 8); memcpy(tag, f + 41, GCM_TAG);
        for (int i = 0; i < RELAY_GROUP_MAX; i++) {
            struct member *p = &g->m[i];
            if (!p->used || gcm(0, p->link, p->peer_role, ctr, F_KEY, f + 9, 32, sk, tag) != 0) continue;
            if (ctr <= p->link_rx) {             /* old: never acted on. A late copy of the key
                                                    we already hold is normal (paths differ) */
                if (!p->have_skey || memcmp(p->skey, sk, 32)) g->st.replays++;
                return 1;
            }
            p->link_rx = ctr;
            if (!p->have_skey || memcmp(p->skey, sk, 32)) { memcpy(p->skey, sk, 32); p->rx_ctr = 0; p->rx_mask = 0; }
            p->have_skey = 1; p->seen_t = now;
            g->st.opened++;
            return 1;
        }
        g->st.not_ours++;
        return 1;
    }
    if (f[0] == F_DATA && n >= DATA_HEAD + 2 + GCM_TAG && n <= DATA_HEAD + 2 + RELAY_GROUP_DATA_MAX + GCM_TAG) {
        uint64_t ctr; uint8_t plain[2 + RELAY_GROUP_DATA_MAX], tag[GCM_TAG];
        size_t cl = n - DATA_HEAD - GCM_TAG;
        memcpy(&ctr, f + 1, 8); memcpy(tag, f + n - GCM_TAG, GCM_TAG);
        for (int i = 0; i < RELAY_GROUP_MAX; i++) {
            struct member *p = &g->m[i];
            if (!p->used || !p->have_skey || gcm(0, p->skey, 0, ctr, F_DATA, f + DATA_HEAD, cl, plain, tag) != 0) continue;
            if (!fresh(p, ctr)) {
                /* seen before. Relay itself delivers a message a second time when its sender's
                 * position was unknown at first and is known now: take the position, nothing else */
                if (in && (in->flags & RELAY_IN_UPDATE) && in->where != RELAY_WHERE_UNKNOWN) {
                    p->where = in->where; p->cars_between = in->cars_between; p->dist_dm = in->dist_dm;
                } else g->st.replays++;
                return 1;
            }
            p->seen_t = now; p->msgs++;
            g->st.opened++;
            if (in) { p->where = in->where; p->cars_between = in->cars_between; p->dist_dm = in->dist_dm; p->rssi = in->rssi_dbm; }
            uint16_t k; memcpy(&k, plain, 2);
            if (k == RELAY_GM_STATUS) {
                if (cl - 2 >= sizeof p->st) memcpy(&p->st, plain + 2, sizeof p->st);
                return 1;
            }
            if (kind) *kind = k;
            if (data) memcpy(data, plain + 2, cl - 2);
            if (len) *len = cl - 2;
            if (from) *from = i;
            return 2;
        }
        g->st.not_ours++;
        return 1;
    }
    g->st.not_ours++;
    return 1;
}

int relay_group_take(relay_group_t *g, const struct relay_msg *m, double now,
                     uint16_t *kind, void *data, size_t *len, int *from) {
    if (m->in.env.type != RELAY_T_PRIVATE) return 0;
    return relay_group_take_frame(g, m->payload, m->in.env.len, &m->in, now, kind, data, len, from);
}

static void fill(const struct member *p, double now, struct relay_group_member *o) {
    memset(o, 0, sizeof *o);
    memcpy(o->name, p->st.name, RELAY_GROUP_NAME);
    o->where = p->where; o->cars_between = p->cars_between; o->dist_dm = p->dist_dm; o->rssi_dbm = p->rssi;
    o->speed_cms = p->st.speed_cms; o->lane = p->st.lane; o->flags = p->st.flags;
    o->age_s = now - p->seen_t; o->msgs = p->msgs; o->ready = p->have_skey;
}

int relay_group_member_get(const relay_group_t *g, int idx, double now, struct relay_group_member *out) {
    if (idx < 0 || idx >= RELAY_GROUP_MAX || !g->m[idx].used) return -1;
    fill(&g->m[idx], now, out);
    return 0;
}

int relay_group_radar(const relay_group_t *g, double now, struct relay_group_member out[RELAY_GROUP_MAX]) {
    int n = 0;
    for (int i = 0; i < RELAY_GROUP_MAX; i++) {
        if (!g->m[i].used || !g->m[i].msgs) continue;
        struct relay_group_member row;
        fill(&g->m[i], now, &row);
        int k = n++;
        while (k > 0 && row.dist_dm < out[k - 1].dist_dm) { out[k] = out[k - 1]; k--; }
        out[k] = row;
    }
    return n;
}

void relay_group_get_stats(const relay_group_t *g, struct relay_group_stats *st) { *st = g->st; }
