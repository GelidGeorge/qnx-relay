/* librelay: the C library a car maker's app uses to talk to other cars through Relay.
 *
 *   #include "relay_api.h"          link with librelay.a
 *
 *   relay_t *r = relay_open();
 *   relay_subscribe(r, MAKERA_T_ROAD_SURFACE, MAKERA_T_ROAD_SURFACE);
 *   relay_send(r, MAKERA_T_ROAD_SURFACE, RELAY_MAKER_A, RELAY_NORMAL, 2, &report, sizeof report);
 *   struct relay_msg m;
 *   if (relay_recv(r, &m, 100) > 0)            // wait up to 100 ms
 *       printf("from %u cars ahead, %.1f m\n", m.in.cars_between, m.in.dist_dm / 10.0);
 *
 * What the library adds over raw /dev/relay:
 *   - typed send/receive with timeouts (QNX kernel timeouts, TimerTimeout, no polling)
 *   - automatic reconnect: if relayd restarts, the next call reopens /dev/relay and
 *     restores this app's subscriptions; apps never see the restart
 *   - never stuck behind a stuck or dying relayd: a call relayd can't even take within
 *     20 ms fails with ETIMEDOUT (kernel timeout on the send phase)
 *   - helpers for the standard safety messages
 * Not thread-safe per handle: use one relay_t per thread.
 */
#ifndef RELAY_API_H
#define RELAY_API_H
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include "relay.h"
#include "relay_types.h"

typedef struct relay relay_t;

struct relay_msg {
    struct relay_in in;                    /* envelope + where the sender is (see relay.h) */
    uint8_t payload[RELAY_MAX_PAYLOAD];
};

/* Open /dev/relay. Returns NULL (errno set) if relayd is not running. */
relay_t *relay_open(void);
void     relay_close(relay_t *r);

/* Receive only types lo..hi (call several times for several ranges).
 * Without any subscription an app receives every type except beacons. */
int relay_subscribe(relay_t *r, uint16_t lo, uint16_t hi);

/* Broadcast a message. urgency: RELAY_SAFETY | RELAY_NORMAL | RELAY_BULK.
 * hop_limit: how many times other cars may pass it on (0 = direct radio range only).
 * Returns 0, or -1 with errno (EAGAIN: this urgency's queue is full; EINVAL; EPERM). */
int relay_send(relay_t *r, uint16_t type, uint16_t maker, int urgency, int hop_limit,
               const void *payload, size_t len);

/* Wait up to timeout_ms for one message (0 = don't wait, -1 = wait forever).
 * Returns payload length (>= 0), or -1 with errno ETIMEDOUT when nothing arrived. */
ssize_t relay_recv(relay_t *r, struct relay_msg *m, int timeout_ms);

int relay_get_stats(relay_t *r, struct relay_stats *st);
unsigned relay_reconnects(const relay_t *r);   /* times the library reopened /dev/relay */

/* Standard safety message: hazard ahead of this car (relayed up to 8 hops). */
int relay_send_hazard(relay_t *r, const struct relay_hazard *hz);
/* Manoeuvre protocol message to cars in direct radio range (see relay.h). */
int relay_send_manoeuvre(relay_t *r, const struct relay_manoeuvre *m);

static inline float relay_msg_dist_m(const struct relay_msg *m) {
    return m->in.dist_dm == RELAY_DIST_NONE ? -1.0f : m->in.dist_dm / 10.0f;
}

#endif
