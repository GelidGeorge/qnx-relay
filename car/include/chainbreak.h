/* ChainBreak: fog pile-up prevention, a safety app on top of Relay.
 *
 *   - When this car's own lidar sees a hazard (or the car has crashed), it broadcasts a
 *     SAFETY hazard message every 200 ms; Relay passes it back car to car.
 *   - When a hazard message arrives from a car Relay knows is AHEAD, the car brakes
 *     automatically, aiming to stop in its own slot in the queue: behind the hazard,
 *     leaving room for every car between it and the hazard. If it cannot stop in time
 *     even braking fully, it steers onto a clear hard shoulder (driving.h).
 *   - A warning that this car's lane is blocked, from a car whose position is unknown
 *     (oncoming traffic), makes the car slow to a speed it can stop from within what
 *     its lidar sees.
 *   - Warnings say which lanes are blocked, so the driver is told not to overtake.
 *   - Lane blocked ahead and the lane beside free: the car asks the cars there to make a
 *     gap and moves over when its own lidar sees one (manoeuvre.h).
 *   - Potholes: lidar can't see one, but a wheel feels it (the suspension's jolt). The
 *     car then warns the cars behind for POTHOLE_WARN_S (HAZARD_POTHOLE, severity
 *     caution, "N m behind me"), and a car warned about a pothole in its lane slows to
 *     30 km/h for it. Every car that still hits it warns again, so the warning lives on.
 *   - All clear: when the danger this car warned about is over (its own lidar no longer
 *     sees it), it says so (HAZARD_OVER, 3 times). A car drops a warning once every car
 *     that warned it has said all clear, and drives on if its own lidar agrees. Only the
 *     car that warned can end its own warning.
 *   - Sense check (driving.h): a warning the car's own lidar shows to be false is dropped,
 *     and the car that sent it is ignored for a while (production: reported, so its
 *     certificate can be revoked).
 *
 * Every car computes its slot the same way (chainbreak_stop_dist), so the cars agree on
 * the queue without talking it over.
 */
#ifndef CHAINBREAK_H
#define CHAINBREAK_H
#include <stdint.h>
#include "carlink.h"
#include "driving.h"
#include "manoeuvre.h"
#include "relay_api.h"

struct chainbreak {
    relay_t *rl;
    double last_tx;                  /* sim time of the last hazard message sent */
    /* what happened, for the end-of-run report */
    uint32_t sent, heard, heard_unknown;
#define CB_SOURCES 7
#define CB_WITNESS_MAX 16
    uint32_t by_source[CB_SOURCES];   /* warnings heard, by RELAY_SRC_* */
    uint32_t witness[CB_WITNESS_MAX]; /* the different cars that reported a hazard */
    unsigned nwitness;
    uint64_t send_worst_ns, first_send_ns;
    double first_hazard_t, first_t;
    unsigned first_hops, first_between;
    float first_dist;
    uint64_t first_age_us;
    float first_rx_latency_us;
    struct relay_hazard first_hazard;  /* first warning this car sent */
    uint8_t broken_down;              /* this car warned of its own breakdown */
    uint8_t lanes_seen;               /* lanes this car has seen blocked during its hazard */
    double first_caution_t;
    uint32_t cautioned;
    /* sense check: the car whose warning this car's own lidar proved false is ignored */
    uint32_t warn_origin;             /* origin of the warning that set the nearest hazard */
    uint32_t distrusted;              /* 0 = none */
    double distrust_until, caught_t;
    float caught_dist;
    uint32_t caught, ignored;
    struct manoeuvre mv;              /* lane changes with help from other cars */
    /* all clear: the cars whose warnings this car is acting on, and its own */
#define CB_ACTIVE_MAX 16
    struct { uint32_t origin; double stop_at, hazard_odo; uint8_t lanes, caution; int8_t lane; } active[CB_ACTIVE_MAX];
    unsigned nactive;
    uint8_t warning_out;              /* this car has warned and not yet said all clear */
    uint8_t over_left;                /* all-clear copies still to send */
    double over_last_tx, first_over_tx_t, last_over_tx_t, first_released_t;
    uint32_t over_sent, over_heard, released;
    /* potholes */
    double jolt_t, jolt_odo, pothole_until, pothole_last_tx;
    float jolt_kmh;
    uint32_t pothole_sent, pothole_heard;
    double first_pothole_t;
    float first_pothole_dist;
};

/* This car's warning: kind, severity and lanes blocked from its own lidar. */
struct relay_hazard chainbreak_hazard(const struct driving *d, const struct car_sense *s);

/* Distance (m) from this car's front bumper to the hazard, and how many cars must stop
 * before this one, from a hazard message. Unknown car count: assume a tightly packed
 * queue (brakes harder, never later). */
void chainbreak_stop_dist(const struct relay_msg *m, float car_len, float *dist_m, int *between);

int  chainbreak_open(struct chainbreak *cb);          /* 0, or -1 with errno */
/* Once per vehicle update, before driving_decide: take in warnings, send our own. */
void chainbreak_update(struct chainbreak *cb, struct driving *d, const struct car_sense *s);
void chainbreak_report(struct chainbreak *cb);

#endif
