/* Private groups on Relay: pairing two cars, or a whole convoy, with a link only they can read.
 *
 *   #include "relay_group.h"        link with librelay.a and -lcrypto
 *
 * Every Relay message is a broadcast that any car can read. A group is a set of cars that
 * know the same CODE (shown on the lead car's dashboard, printed on a trailer, sent by the
 * fleet's office). Members find each other, agree keys, and from then on:
 *
 *   private messages   one encrypted copy reaches every member. Cars outside the group
 *                      pass it on like any message but can't read it, change it or replay
 *                      it, and can't tell which cars are in the group: a private message
 *                      carries no member or group id.
 *   radar              every member shares its speed and lane privately once a second.
 *                      Relay's own positioning (lidar gaps, not GPS) says where each of
 *                      those messages came from, so each member has a table of the others:
 *                      ahead or behind, how far, how many cars in between, how fast.
 *
 * How members agree keys (all inside RELAY_T_PRIVATE messages, urgency NORMAL):
 *
 *   HELLO   my fresh X25519 public key + a tag proving I know the code
 *   KEY     to one member, under the key the two of us derive (X25519 + the code, HKDF):
 *           my own sending key, a random AES-256 key made when I started
 *   DATA    to the group, under my sending key (AES-256-GCM): counter, message, tag.
 *           A counter seen before, or more than 64 behind the newest, is a replay: dropped.
 *
 * Keys are new every time an app starts, so recording today's traffic and stealing the code
 * later opens nothing. What the code must be: long and random (16 characters or more, as
 * relay_group_make_code gives). A short PIN could be guessed from one recorded HELLO by a
 * car that is there while the group forms; a production system would use a password-
 * authenticated key exchange (SPAKE2) or per-vehicle certificates for that step.
 *
 * A group is for sharing and coordination. It is never a way round the safety rule: a
 * private message, like any message, can only make a car more careful.
 */
#ifndef RELAY_GROUP_H
#define RELAY_GROUP_H
#include <stddef.h>
#include <stdint.h>
#include "relay_api.h"

#define RELAY_T_PRIVATE      0x0101u   /* standard type: a private group's messages */
#define RELAY_GROUP_MAX      8         /* other members a car keeps track of */
#define RELAY_GROUP_HOPS     4         /* private messages are passed on this many times */
#define RELAY_GROUP_DATA_MAX 512       /* largest private message */
#define RELAY_GROUP_NAME     12

/* Message kinds inside a private message (the app's own start at RELAY_GM_APP). */
#define RELAY_GM_STATUS 0x0001u        /* radar: struct relay_group_status, handled by the library */
#define RELAY_GM_APP    0x0100u

struct __attribute__((packed)) relay_group_status {
    uint16_t speed_cms;
    uint8_t  lane;
    uint8_t  flags;                    /* the app's own meaning */
    char     name[RELAY_GROUP_NAME];
};

/* One row of the radar: a member, as last heard. */
struct relay_group_member {
    char     name[RELAY_GROUP_NAME + 1];
    uint8_t  where;                    /* RELAY_WHERE_AHEAD / BEHIND / UNKNOWN, from Relay */
    uint8_t  cars_between;
    uint32_t dist_dm;                  /* RELAY_DIST_NONE if unknown */
    int8_t   rssi_dbm;
    uint16_t speed_cms;
    uint8_t  lane, flags;
    double   age_s;                    /* since its last private message */
    uint32_t msgs;                     /* private messages opened from it */
    int      ready;                    /* 1: we hold its sending key */
};

struct relay_group_stats {
    uint32_t hellos_tx, keys_tx, data_tx;
    uint32_t seen;                     /* private messages received, anyone's */
    uint32_t opened;                   /* ... that were this group's and passed every check */
    uint32_t not_ours;                 /* ... that no key of ours opens: another group's, or a
                                          KEY meant for a different member */
    uint32_t replays;                  /* ... genuine, but a counter already used or too old */
    uint32_t bad_hello;                /* HELLOs whose tag doesn't match our code */
};

typedef struct relay_group relay_group_t;

/* A new random code, 19 characters ("K7Q2-M9XD-4TFA-B8RW"), about 80 bits. */
void relay_group_make_code(char out[20]);

/* Join (or start) the group with this code. `name` is what the other members' radar shows. */
relay_group_t *relay_group_open(relay_t *r, const char *code, const char *name);
void relay_group_close(relay_group_t *g);

/* Call a few times a second with the time in seconds (any steady clock): sends HELLO while
 * members are being found (often at first, every 2 s afterwards for late joiners), and the
 * radar status once a second. */
void relay_group_tick(relay_group_t *g, double now, float speed_ms, uint8_t lane, uint8_t flags);
/* Stop announcing: no more HELLOs, so no new members and nothing that marks this car. */
void relay_group_seal(relay_group_t *g);

/* Send a private message to the group. kind >= RELAY_GM_APP. Returns 0, or -1 (errno). */
int relay_group_send(relay_group_t *g, uint16_t kind, const void *data, size_t len);

/* Give it every received message. Returns
 *   0  not a private message
 *   1  a private message handled inside (HELLO, KEY, radar status), or not ours
 *   2  a private message for the app: *kind, data (up to RELAY_GROUP_DATA_MAX), *len and
 *      *from (index for relay_group_radar) are filled in */
int relay_group_take(relay_group_t *g, const struct relay_msg *m, double now,
                     uint16_t *kind, void *data, size_t *len, int *from);

/* The radar: members heard from, nearest first (unknown positions last). Returns the count. */
int relay_group_radar(const relay_group_t *g, double now, struct relay_group_member out[RELAY_GROUP_MAX]);
/* One member by index (as *from above). Returns 0, or -1. */
int relay_group_member_get(const relay_group_t *g, int idx, double now, struct relay_group_member *out);
void relay_group_get_stats(const relay_group_t *g, struct relay_group_stats *st);

/* For tests: run the group over your own transport instead of Relay. `tx` sends one frame
 * to everyone else; feed received frames to relay_group_take_frame. */
typedef int (*relay_group_tx_fn)(void *ctx, const void *frame, size_t len);
relay_group_t *relay_group_open_with(relay_group_tx_fn tx, void *ctx, const char *code, const char *name);
int relay_group_take_frame(relay_group_t *g, const void *frame, size_t n, const struct relay_in *in,
                           double now, uint16_t *kind, void *data, size_t *len, int *from);

#endif
