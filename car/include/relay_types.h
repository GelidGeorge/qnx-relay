/* Relay message registry: which type numbers mean what. See docs/message-registry.md.
 *
 *   0x0000-0x00FF  safety, reserved, defined here. Always sent RELAY_SAFETY.
 *   0x0100-0x7FFF  standard, defined here.
 *   0x8000-0xFFFF  car-maker defined. The envelope's `maker` field says whose; two makers
 *                  may use the same number for different things. Relay carries the
 *                  payload without reading it.
 */
#ifndef RELAY_TYPES_H
#define RELAY_TYPES_H
#include <stdint.h>

/* ---- safety (payload layouts in relay.h) ---- */
/* RELAY_T_HAZARD     0x0001  struct relay_hazard */
/* RELAY_T_HARD_BRAKE 0x0002  struct relay_hazard */
/* RELAY_T_TEST_PING  0x00F0  measurement only (car/src/relay_bench.c): a ping on the safety path */
/* RELAY_T_TEST_PONG  0x00F1  its answer */

/* ---- standard ---- */
/* RELAY_T_BEACON     0x0100  struct relay_beacon (relayd only) */
/* RELAY_T_PRIVATE    0x0101  a private group's messages, encrypted (relay_group.h) */

/* ---- registered car makers (example registry) ---- */
#define RELAY_MAKER_NONE    0x0000u
#define RELAY_MAKER_A       0x0A01u     /* "Maker A": the example app in car/src/maker_a.c */
#define RELAY_MAKER_TEST    0x7E57u     /* the conformance test (car/src/relay_conformance.c) */

/* ---- conformance test's own types (maker RELAY_MAKER_TEST) ---- */
#define RELAY_TEST_T_STATS_REQ 0x8F00u  /* tester -> device under test: report relayd's counters */
#define RELAY_TEST_T_STATS     0x8F01u  /* the counters */
#define RELAY_TEST_T_ACK       0x8F02u  /* device under test: "relayd delivered this message to me" */

/* ---- Maker A's own message types ---- */
#define MAKERA_T_ROAD_SURFACE  0x8001u  /* road grip measured by this car: struct makera_road */
#define MAKERA_T_MAP_TILE      0x8002u  /* bulk map data shared between Maker A cars */

struct __attribute__((packed)) makera_road {
    uint8_t  grip_pct;        /* estimated tyre grip, 100 = dry asphalt */
    uint8_t  surface;         /* 0 dry, 1 wet, 2 oil, 3 gravel */
    uint16_t speed_cms;       /* reporting car's speed */
    uint32_t seq;
};

#endif
