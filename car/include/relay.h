/* Relay: an open car-to-car message layer for QNX.
 *
 * relayd presents /dev/relay. Any program on the car (a safety app such as ChainBreak,
 * or a car maker's own app) opens it and:
 *   write()  struct relay_out header + payload  -> broadcast to nearby cars
 *   read()   struct relay_in  header + payload  <- one message from another car
 *            (blocks until one arrives; O_NONBLOCK returns EAGAIN when none)
 *   devctl() RELAY_DCMD_SUBSCRIBE  only receive these message types
 *            RELAY_DCMD_STATS      counters for this car
 *
 * relayd does the rest: it wraps the payload in the envelope below, stamps it with the
 * car's lidar-measured gaps (no GPS), passes safety messages on hop by hop with duplicate
 * suppression, and sends by urgency: SAFETY goes out at once at the writer's priority
 * (QNX priority inheritance through message passing), NORMAL and BULK wait in queues
 * served by a lower-priority thread, BULK rate-limited.
 */
#ifndef RELAY_H
#define RELAY_H
#include <stdint.h>
#include <devctl.h>

#define RELAY_DEV        "/dev/relay"
#define RELAY_MAGIC      0x5952u      /* bytes 'R','Y' */
#define RELAY_VERSION    3u

/* urgency */
enum { RELAY_SAFETY = 0, RELAY_NORMAL = 1, RELAY_BULK = 2, RELAY_NURGENCY };

/* message types: 0x0000-0x00FF safety (reserved), 0x0100-0x7FFF standard,
 * 0x8000-0xFFFF car-maker defined (meaning depends on the `maker` field).
 * Safety types must be sent with RELAY_SAFETY, and RELAY_SAFETY only with safety types.
 * Sending RELAY_SAFETY also needs the QNX ability RELAY_SAFETY_ABILITY: relayd creates it
 * for root processes only, so an app run as an ordinary user cannot send safety messages. */
#define RELAY_T_SAFETY_LAST   0x00FFu
#define RELAY_SAFETY_ABILITY  "relay/safety"
#define RELAY_T_HAZARD        0x0001u   /* hazard ahead: payload struct relay_hazard */
#define RELAY_T_HARD_BRAKE    0x0002u
#define RELAY_T_MANOEUVRE     0x0003u   /* manoeuvre negotiation: payload struct relay_manoeuvre */
#define RELAY_T_TEST_PING     0x00F0u   /* measurement only (relay_bench): ping on the safety path */
#define RELAY_T_TEST_PONG     0x00F1u   /* its answer */
#define RELAY_T_BEACON        0x0100u   /* periodic "I am here", never relayed */
#define RELAY_T_MAKER_FIRST   0x8000u

/* On-air envelope (little-endian, packed), followed by `len` payload bytes. */
struct __attribute__((packed)) relay_env {
    uint16_t magic;
    uint8_t  version;
    uint8_t  urgency;
    uint16_t type;
    uint16_t maker;           /* 0 = standard type; else car-maker id for 0x8000+ types */
    uint32_t origin;          /* originator's rotating id (changes every few minutes: privacy) */
    uint32_t msg_id;          /* originator's counter; (origin, msg_id) identifies a message */
    uint32_t sender;          /* rotating id of the car that transmitted this copy */
    uint8_t  hops;            /* times relayed so far */
    uint8_t  hop_limit;       /* relay no further once hops == hop_limit */
    uint16_t len;
    uint32_t age_us;          /* time spent inside cars since origin, summed per hop */
    int16_t  gap_ahead_dm;    /* transmitter's lidar gap to the vehicle ahead, -1 = none seen */
    int16_t  gap_behind_dm;   /* transmitter's lidar gap to the vehicle behind, -1 = none seen */
    uint16_t speed_cms;       /* transmitter's speed */
    uint16_t chain_dm;        /* distance from origin's front bumper back to the transmitter's
                                 front bumper along the chain of relays; 0xFFFF = unknown */
    uint8_t  chain_cars;      /* vehicles between origin and transmitter; 0xFF = unknown */
    uint8_t  flags;           /* RELAY_ENV_* */
    uint32_t time_ms;         /* originator's clock when sent (shared vehicle time, ms);
                                 signed, so an old message cannot be replayed later */
};
#define RELAY_ENV_SIGNED  0x01u   /* the originator's 8-byte tag follows the payload (relayd -k):
                                     it covers what no relay changes, including time_ms */
#define RELAY_ENV_HOPSIG  0x02u   /* then the transmitting car's 8-byte tag over the whole
                                     frame: the fields each car fills in on the way (sender,
                                     gaps, speed, chain, hops, age) cannot be changed either */
#define RELAY_TAG_LEN     8
#define RELAY_ENV_CERT    0x04u   /* per-vehicle certificates (relayd -c): in place of the 8-byte
                                     tags, the originator's ECDSA P-256 signature and its
                                     certificate follow the payload, then the transmitting
                                     car's signature over the whole frame (relay_cert.h) */
#define RELAY_ENV_HOPCERT 0x08u   /* a relayed copy: the transmitting car is not the originator,
                                     so its own certificate follows its signature */
#define RELAY_SIG_LEN     64      /* ECDSA P-256 signature, r || s */
#define RELAY_PUB_LEN     33      /* P-256 public key, compressed point */
#define RELAY_CERT_LEN    (8 + RELAY_PUB_LEN + RELAY_SIG_LEN)
#define RELAY_TRAILER_MAX (2 * (RELAY_SIG_LEN + RELAY_CERT_LEN))   /* the most that follows a payload */

#define RELAY_FRAME_MAX   1024
#define RELAY_MAX_PAYLOAD (RELAY_FRAME_MAX - (int)sizeof(struct relay_env) - RELAY_TRAILER_MAX)
#define RELAY_HOP_LIMIT_MAX 16       /* no message may ask to be relayed further */
#define RELAY_GAP_NONE    (-1)
#define RELAY_CHAIN_NONE  0xFFFFu

/* write() to /dev/relay: this header then `len` payload bytes */
struct __attribute__((packed)) relay_out {
    uint16_t type;
    uint16_t maker;
    uint8_t  urgency;
    uint8_t  hop_limit;       /* 0 = only cars in direct radio range */
    uint16_t len;
};

/* read() from /dev/relay: this header then env.len payload bytes.
 * relayd works out where the originator is relative to this car, without GPS, from
 * beacons: each car's front lidar gap must match the rear lidar gap reported by the car
 * ahead (they measure the same physical gap), with signal strength as a cross-check.
 * Chaining those matches gives every car an ordered list of the cars ahead of it. */
enum { RELAY_WHERE_UNKNOWN = 0, RELAY_WHERE_AHEAD = 1, RELAY_WHERE_BEHIND = 2 };
#define RELAY_IN_UPDATE   0x01u       /* repeat delivery: position now known */
#define RELAY_DIST_NONE   0xFFFFFFFFu
#define RELAY_COUNT_NONE  0xFFu
struct __attribute__((packed)) relay_in {
    struct relay_env env;
    int16_t  rssi_dbm;
    uint8_t  where;           /* RELAY_WHERE_* : originator relative to this car */
    uint8_t  flags;
    uint32_t dist_dm;         /* this car's front bumper to originator's front bumper */
    uint8_t  cars_between;    /* vehicles between this car and the originator */
    uint8_t  reserved[3];
    uint64_t rx_mono_ns;      /* CLOCK_MONOTONIC when this car's radio received it */
};

/* payload of RELAY_T_BEACON: the cars this car knows to be ahead of it, nearest first */
#define RELAY_AHEAD_MAX 16
struct __attribute__((packed)) relay_ahead { uint32_t id; uint32_t dist_dm; };
/* Relay is a message layer, not a perception system: it does not care which sensors a car
 * has. A car says what it has and how far it can see right now, and each warning says what
 * kind of evidence is behind it, so cars from different makers, with lidar, radar, cameras
 * or none of them, can weigh each other's messages. */
#define RELAY_HAS_LIDAR   0x01u
#define RELAY_HAS_RADAR   0x02u
#define RELAY_HAS_CAMERA  0x04u
struct __attribute__((packed)) relay_beacon {
    uint8_t n;
    uint8_t sensors;          /* RELAY_HAS_*: the forward sensors this car has; 0 = not stated */
    uint16_t sight_m;         /* how far those sensors see ahead right now (fog, rain, night
                                 shorten it), metres; 0 = not stated */
    struct relay_ahead ahead[RELAY_AHEAD_MAX];
};

/* payload of RELAY_T_HAZARD */
enum { HAZARD_STOPPED_OBJECT = 1, HAZARD_HARD_BRAKING = 2, HAZARD_COLLISION = 3,
       HAZARD_POTHOLE = 4,        /* felt by a wheel (lidar can't see it); severity CAUTION;
                                     gap_dm is how far BEHIND the origin's front bumper it is,
                                     lanes_blocked has the lane it is in (still drivable) */
       HAZARD_BREAKDOWN = 5,      /* the sender itself has broken down and stands in its lane;
                                     severity DANGER, gap 0: the sender is the hazard */
       HAZARD_OVER = 6 };         /* all clear: the hazard this origin warned about is over.
                                     Severity NONE; lanes_blocked repeats the lanes it had
                                     reported. Only the origin's own warnings end with it: it
                                     is signed like any message, so no car can call off
                                     another car's warning. Sent 3 times, 200 ms apart. */
/* How serious, so receivers can decide how far to react (see the developer guide):
 *   CAUTION   traffic ahead braking hard; the road is still moving
 *   DANGER    something stopped in a lane
 *   CRITICAL  a crash, or more than one lane blocked: the road is closed here
 *   NONE      only with HAZARD_OVER */
enum { SEVERITY_NONE = 0, SEVERITY_CAUTION = 1, SEVERITY_DANGER = 2, SEVERITY_CRITICAL = 3 };
struct __attribute__((packed)) relay_hazard {
    uint8_t  kind;            /* HAZARD_* */
    uint8_t  severity;        /* SEVERITY_* */
    uint16_t gap_dm;          /* origin's lidar gap to the hazard */
    uint16_t closing_cms;     /* how fast the origin is closing on it */
    uint16_t origin_speed_cms;
    uint8_t  lanes_blocked;   /* bit n: lane n blocked at the hazard (road lane numbers) */
    uint8_t  origin_lane;     /* lane the origin is in */
    uint8_t  origin_westbound;/* origin's direction of travel (compass) */
    uint8_t  source;          /* RELAY_SRC_*: what the origin knows this from */
};
/* The evidence behind a warning. Receivers decide what each is worth to them; Relay only
 * carries it. (This demo's cars produce LIDAR, WHEEL and SELF. CAMERA, RADAR and DRIVER are
 * defined so a maker's perception software can report through the same message.) */
enum { RELAY_SRC_UNSTATED = 0,
       RELAY_SRC_LIDAR = 1,     /* measured by lidar */
       RELAY_SRC_RADAR = 2,     /* measured by radar */
       RELAY_SRC_CAMERA = 3,    /* recognised in a camera image */
       RELAY_SRC_WHEEL = 4,     /* felt by the wheels or suspension (a pothole) */
       RELAY_SRC_SELF = 5,      /* the origin's own state: it has crashed or broken down */
       RELAY_SRC_DRIVER = 6 };  /* a person in the car reported it */

/* payload of RELAY_T_MANOEUVRE: asking nearby cars to help with a lane change.
 *
 *   requester                         cars in the lane it wants
 *     REQUEST (MAKE_GAP, nonce) ───────▶  each car near it decides from ITS OWN sensors:
 *                                         ahead of the requester: speed up, if its lane
 *                                         ahead is clear; behind it: slow down, if nothing
 *                                         is close behind. Otherwise it refuses.
 *     ◀─────── ACCEPT (SPEED_UP / SLOW_DOWN) or REJECT (reason)
 *     changes lane when ITS OWN lidar sees the gap
 *     DONE (or CANCEL) ───────────────▶  helpers go back to normal
 *
 * The rule that makes it safe: a message can only make a car more careful. ACCEPT never
 * moves the requester; only its own sensors do. A helper stops helping the moment its own
 * sensors say it is no longer safe. So a lost answer, an old car that cannot answer, or a
 * hacked car sending fake ACCEPTs can delay a manoeuvre but never cause a collision.
 * Sent as SAFETY. Lane changes and passes: direct radio range only (hop limit 0); requests to
 * the cars behind (KEEP_GAP, STOP, FOLLOW) and their answers: passed on up to 8 hops
 * (RELAY_REQ_HOPS, relay_api.h). The nonce is random per request
 * (the requester does not know its own rotating id); answers repeat it. */
enum { MNV_REQUEST = 1, MNV_ACCEPT = 2, MNV_REJECT = 3, MNV_CANCEL = 4, MNV_DONE = 5 };
/* REQUEST: what for. PASS: "I want to overtake through your lane, the oncoming lane";
 * PASSING: "I am in your lane now, overtaking". Only cars coming the other way in to_lane
 * answer, with REJECT ONCOMING ("I am in that lane, coming towards you"), until they have
 * gone past the requester. A pass needs no ACCEPT: silence is not permission either, the
 * requester still passes only when its own lidar sees the lane clear. */
enum { MNV_MAKE_GAP = 1, MNV_PASS = 2, MNV_PASSING = 3,
/* Requests to the cars BEHIND the requester in its lane (each answers for itself, from its own
 * sensors, ACCEPT or REJECT; see "Requests to the cars behind" in docs/relay-protocol.md):
 *   KEEP_GAP  "keep at least arg dm behind the car ahead of you" (a heavy load, a trailer)
 *   STOP      "I will stop arg dm ahead of my front bumper: stop behind me, in your slot"
 *   FOLLOW    "follow me as a convoy at arg dm" (each car follows the car ahead of it, at
 *             the requester's speed at most, and never closer than it can stop from)
 * Repeated every second while they stand (STOP every 200 ms); DONE ends them. */
       MNV_KEEP_GAP = 4, MNV_STOP = 5, MNV_FOLLOW = 6 };
enum { MNV_ACT_SPEED_UP = 1, MNV_ACT_SLOW_DOWN = 2,             /* ACCEPT: what the helper does */
       MNV_ACT_KEEP_ROOM = 3,     /* to PASS/PASSING, from the car behind the requester in its
                                     lane: "I'm keeping room behind the car you're passing, for
                                     you to drop back into", and it won't overtake meanwhile */
       MNV_ACT_KEEPING = 4,       /* to KEEP_GAP or FOLLOW: arg = the gap it keeps (dm), which
                                     may be more than asked: never less than it can stop from */
       MNV_ACT_STOPPING = 5 };    /* to STOP: arg = distance to its own stop point (dm) */
enum { MNV_R_NO_ROOM_AHEAD = 1, MNV_R_TRAFFIC_BEHIND = 2,         /* REJECT: why */
       MNV_R_BRAKING = 3, MNV_R_NOT_SAFE_NOW = 4, MNV_R_ONCOMING = 5,
       MNV_R_TOO_FAST = 6,        /* FOLLOW: your speed is more than I can stop from within what
                                     my own sensors see */
       MNV_R_RISK = 7 };          /* the car's risk advisor (decide.h) judges it unsafe now */
struct __attribute__((packed)) relay_manoeuvre {
    uint8_t  op;              /* MNV_REQUEST .. MNV_DONE */
    uint8_t  what;            /* REQUEST: MNV_MAKE_GAP..MNV_FOLLOW; ACCEPT: MNV_ACT_*; REJECT: MNV_R_* */
    uint8_t  from_lane;       /* the requester's lane */
    uint8_t  to_lane;         /* the lane it wants */
    uint32_t nonce;           /* identifies the request */
    uint16_t speed_cms;       /* sender's speed */
    uint16_t arg;             /* KEEP_GAP, FOLLOW: gap (dm); STOP: stop point ahead of the
                                 requester (dm); in ACCEPT KEEPING / STOPPING: see above */
};

/* devctl */
struct relay_sub { uint16_t lo, hi; };          /* receive types lo..hi (inclusive) */
struct relay_stats {
    uint32_t tx[RELAY_NURGENCY];                 /* frames sent, by urgency (own + relayed) */
    uint32_t rx, rx_bad, dup, delivered, relayed, hop_limited, queue_full;
    uint32_t id_rotations;
    uint32_t safety_tx_worst_us;                 /* app write -> radio write, worst case */
    uint32_t relay_worst_us;                     /* radio in -> relayed copy out, worst case */
    uint32_t bad_sig;                            /* dropped: missing or wrong signature */
    uint32_t mode;                               /* RELAY_MODE_* flags relayd runs with */
    uint32_t stale;                              /* dropped: signed but too old (replayed) */
    uint32_t denied;                             /* refused: app lacks the safety ability */
    uint32_t expired;                            /* relayed copies not sent: already too old */
    uint32_t tampered;                           /* dropped: changed on the way (hop tag wrong) */
    uint32_t revoked;                            /* dropped: signed by a revoked certificate */
    uint32_t id_clash;                           /* dropped: a Relay id in use by another certificate */
};
#define RELAY_MODE_NO_INHERIT  0x1u   /* -I: priority inheritance off (experiment) */
#define RELAY_MODE_ONE_QUEUE   0x2u   /* -n: no urgency levels, one queue (experiment) */
#define RELAY_MODE_SIGNED      0x4u   /* -k: messages signed and checked */
#define RELAY_MODE_ORIGIN_ONLY 0x8u   /* -O: no hop tag, originator's tag only (experiment) */
#define RELAY_MODE_CERTS      0x10u   /* -c: per-vehicle certificates and ECDSA signatures */
#define RELAY_DCMD_SUBSCRIBE  __DIOT(_DCMD_MISC, 0x51, struct relay_sub)
#define RELAY_DCMD_CLEAR_SUBS __DION(_DCMD_MISC, 0x52)
#define RELAY_DCMD_STATS      __DIOF(_DCMD_MISC, 0x53, struct relay_stats)

#endif
