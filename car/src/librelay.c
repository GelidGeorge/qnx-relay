/* librelay: client library for /dev/relay. See include/relay_api.h. */
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/neutrino.h>

#include "relay_api.h"

#define MAX_SUBS 8

struct relay {
    int fd;
    int nonblock;            /* current O_NONBLOCK state of fd */
    struct relay_sub subs[MAX_SUBS];
    int nsubs;
    unsigned reconnects;
};

static int reopen(relay_t *r) {
    if (r->fd != -1) close(r->fd);
    r->fd = open(RELAY_DEV, O_RDWR);
    r->nonblock = 0;
    if (r->fd == -1) return -1;
    for (int i = 0; i < r->nsubs; i++)
        devctl(r->fd, RELAY_DCMD_SUBSCRIBE, &r->subs[i], sizeof r->subs[i], NULL);
    r->reconnects++;
    return 0;
}

/* If relayd can't even take a request within this long, it is stuck or dying: give up
 * (ETIMEDOUT) rather than wait. A QNX kernel timeout on the SEND phase of the message pass,
 * so a request relayd has taken is always answered. */
#define SEND_TIMEOUT_MS 20
static void send_timeout(void) {
    uint64_t ns = (uint64_t)SEND_TIMEOUT_MS * 1000000u;
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND, NULL, &ns, NULL);
}

/* relayd went away (crashed or restarted): these are the errors a dead server gives. */
static int server_gone(int e) { return e == EBADF || e == ESRCH || e == ENOENT || e == ENOTCONN || e == EIO; }

relay_t *relay_open(void) {
    relay_t *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->fd = open(RELAY_DEV, O_RDWR);
    if (r->fd == -1) { int e = errno; free(r); errno = e; return NULL; }
    return r;
}

void relay_close(relay_t *r) {
    if (!r) return;
    if (r->fd != -1) close(r->fd);
    free(r);
}

int relay_subscribe(relay_t *r, uint16_t lo, uint16_t hi) {
    if (r->nsubs == MAX_SUBS) { errno = ENOSPC; return -1; }
    r->subs[r->nsubs++] = (struct relay_sub){ lo, hi };
    int rc = devctl(r->fd, RELAY_DCMD_SUBSCRIBE, &r->subs[r->nsubs - 1], sizeof(struct relay_sub), NULL);
    if (rc != EOK && server_gone(rc) && reopen(r) == 0) rc = EOK;   /* reopen re-applies all */
    if (rc != EOK) { errno = rc; return -1; }
    return 0;
}

int relay_send(relay_t *r, uint16_t type, uint16_t maker, int urgency, int hop_limit,
               const void *payload, size_t len) {
    if (len > RELAY_MAX_PAYLOAD || urgency < 0 || urgency >= RELAY_NURGENCY || hop_limit < 0 || hop_limit > 255) {
        errno = EINVAL; return -1;
    }
    struct { struct relay_out h; uint8_t p[RELAY_MAX_PAYLOAD]; } __attribute__((packed)) w;
    w.h = (struct relay_out){ type, maker, (uint8_t)urgency, (uint8_t)hop_limit, (uint16_t)len };
    memcpy(w.p, payload, len);
    for (int attempt = 0; attempt < 2; attempt++) {
        if (r->fd == -1 && reopen(r) == -1) return -1;
        send_timeout();
        if (write(r->fd, &w, sizeof w.h + len) == (ssize_t)(sizeof w.h + len)) return 0;
        if (errno == ETIMEDOUT) return -1;                 /* stuck or dying: don't wait */
        if (!server_gone(errno) || reopen(r) == -1) return -1;
    }
    return -1;
}

ssize_t relay_recv(relay_t *r, struct relay_msg *m, int timeout_ms) {
    for (int attempt = 0; attempt < 2; attempt++) {
        if (r->fd == -1 && reopen(r) == -1) return -1;
        /* timeout 0: ask relayd not to wait (O_NONBLOCK; a zero kernel timeout would
         * fire even while relayd is answering). timeout > 0: a QNX kernel timeout on the
         * read's message pass (TimerTimeout): no polling, no extra thread. */
        int want_nb = timeout_ms == 0;
        if (want_nb != r->nonblock) {
            int fl = fcntl(r->fd, F_GETFL);
            fcntl(r->fd, F_SETFL, want_nb ? (fl | O_NONBLOCK) : (fl & ~O_NONBLOCK));
            r->nonblock = want_nb;
        }
        if (timeout_ms > 0) {
            uint64_t ns = (uint64_t)timeout_ms * 1000000u;
            TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns, NULL);
        } else if (timeout_ms == 0) {
            send_timeout();
        }
        ssize_t n = read(r->fd, m, sizeof *m);
        if (n >= (ssize_t)sizeof m->in) return n - (ssize_t)sizeof m->in;
        if (n == -1 && (errno == ETIMEDOUT || errno == EAGAIN)) { errno = ETIMEDOUT; return -1; }
        if (n == -1 && errno == EINTR) { errno = ETIMEDOUT; return -1; }
        if (n >= 0) { errno = EIO; return -1; }
        if (!server_gone(errno) || reopen(r) == -1) return -1;
    }
    return -1;
}

int relay_get_stats(relay_t *r, struct relay_stats *st) {
    memset(st, 0, sizeof *st);
    int rc = devctl(r->fd, RELAY_DCMD_STATS, st, sizeof *st, NULL);
    if (rc != EOK) { errno = rc; return -1; }
    return 0;
}

unsigned relay_reconnects(const relay_t *r) { return r->reconnects; }

int relay_send_hazard(relay_t *r, const struct relay_hazard *hz) {
    return relay_send(r, RELAY_T_HAZARD, RELAY_MAKER_NONE, RELAY_SAFETY, 8, hz, sizeof *hz);
}
int relay_send_manoeuvre(relay_t *r, const struct relay_manoeuvre *m) {
    return relay_send(r, RELAY_T_MANOEUVRE, RELAY_MAKER_NONE, RELAY_SAFETY, 0, m, sizeof *m);
}

/* ---- requests and grouped replies (relay_api.h) ---- */
static uint64_t mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

int relay_request_send(relay_t *r, struct relay_request *q, uint8_t what, uint8_t from_lane,
                       uint8_t to_lane, uint16_t arg, float speed_ms) {
    if (!q->nonce) {
        uint32_t n;
        do n = (uint32_t)(mono_ns() * 2654435761u) ^ (uint32_t)getpid() ^ (uint32_t)random(); while (!n);
        *q = (struct relay_request){ .nonce = n, .first_ns = mono_ns() };
    }
    q->what = what; q->from_lane = from_lane; q->to_lane = to_lane; q->arg = arg;
    struct relay_manoeuvre m = { .op = MNV_REQUEST, .what = what, .from_lane = from_lane, .to_lane = to_lane,
                                 .nonce = q->nonce, .speed_cms = (uint16_t)(speed_ms * 100), .arg = arg };
    /* to every car behind in the lane, not only those in direct radio range: passed on car
     * to car like a hazard warning (each car decides only for itself) */
    if (relay_send(r, RELAY_T_MANOEUVRE, RELAY_MAKER_NONE, RELAY_SAFETY, RELAY_REQ_HOPS, &m, sizeof m) != 0) return -1;
    if (!q->first_arg && q->sends == 0) q->first_arg = arg;
    q->sent_ns = mono_ns(); q->sends++;
    return 0;
}

int relay_request_done(relay_t *r, struct relay_request *q, float speed_ms) {
    if (!q->nonce) return 0;
    struct relay_manoeuvre m = { .op = MNV_DONE, .from_lane = q->from_lane, .to_lane = q->to_lane,
                                 .nonce = q->nonce, .speed_cms = (uint16_t)(speed_ms * 100) };
    return relay_send(r, RELAY_T_MANOEUVRE, RELAY_MAKER_NONE, RELAY_SAFETY, RELAY_REQ_HOPS, &m, sizeof m);
}

int relay_reply_send(relay_t *r, const struct relay_manoeuvre *a) {
    return relay_send(r, RELAY_T_MANOEUVRE, RELAY_MAKER_NONE, RELAY_SAFETY, RELAY_REQ_HOPS, a, sizeof *a);
}

int relay_request_take(struct relay_request *q, const struct relay_msg *m) {
    if (!q->nonce || m->in.env.type != RELAY_T_MANOEUVRE || m->in.env.len < sizeof(struct relay_manoeuvre)) return 0;
    struct relay_manoeuvre a;
    memcpy(&a, m->payload, sizeof a);
    if (a.nonce != q->nonce || (a.op != MNV_ACCEPT && a.op != MNV_REJECT)) return 0;
    int k = 0;
    while (k < q->n && q->r[k].origin != m->in.env.origin) k++;
    if (k == q->n) {
        if (q->n == RELAY_REQ_REPLIES) return 1;          /* table full: counted as heard only */
        q->n++;
        q->r[k] = (struct relay_reply){ .origin = m->in.env.origin };
    }
    struct relay_reply *y = &q->r[k];
    y->op = a.op; y->what = a.what; y->arg = a.arg; y->speed_cms = a.speed_cms;
    y->where = m->in.where; y->cars_between = m->in.cars_between; y->dist_dm = m->in.dist_dm;
    y->rx_ns = m->in.rx_mono_ns; y->answers++;
    return 1;
}

void relay_request_count(const struct relay_request *q, int *accepted, int *rejected) {
    *accepted = *rejected = 0;
    for (int k = 0; k < q->n; k++) {
        if (q->r[k].op == MNV_ACCEPT) (*accepted)++;
        else (*rejected)++;
    }
}
