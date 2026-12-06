/* Manoeuvre protocol: cars helping each other change lane (message format: relay.h,
 * struct relay_manoeuvre; rules: docs/relay-protocol.md).
 *
 * Requester: this car's lane is reported blocked ahead and a lane beside it going the
 * same way is not. It asks the cars in that lane to make a gap (REQUEST every 200 ms)
 * and moves over only when its OWN lidar sees the gap (driving_gap_clear). DONE when it
 * has arrived; CANCEL when it gives up (no gap within MNV_GIVE_UP_S) or no longer needs to.
 *
 * Helper: a car in the wanted lane, near the requester as its own lidar sees it. Ahead of
 * the requester it speeds up, behind it slows down, each only while its own sensors say
 * that is safe (room ahead to speed up; nothing close behind to slow down). It answers
 * ACCEPT with what it does, or REJECT with why not, and stops helping the moment it is no
 * longer safe (REJECT NOT_SAFE_NOW), on DONE or CANCEL, or after MNV_HELP_S.
 *
 * Overtaking (driver -P, driving.h): before pulling out into the oncoming lane, the car
 * asks that lane (REQUEST PASS every 200 ms, PASSING once it is out). A car coming the
 * other way in that lane answers REJECT ONCOMING until it has gone past the requester (it
 * tells from the requester's signal strength, which peaks as they pass and then falls).
 * An answer holds the pass for PASS_HOLD_S; a car that hears PASSING while coming the
 * other way also slows down (caution), as a car may be in its lane ahead.
 *
 * Never less careful: no message makes a car change lane, speed up into something or
 * brake with someone close behind. Messages only ask; each car's own sensors decide.
 */
#ifndef MANOEUVRE_H
#define MANOEUVRE_H
#include <stdint.h>
#include "carlink.h"
#include "driving.h"
#include "relay_api.h"
#include "decide.h"

#define MNV_REQUEST_EVERY_S 0.2
#define MNV_GIVE_UP_S       8.0
#define MNV_HELP_S          1.0       /* a helper keeps helping this long after the last request */
#define MNV_ROOM_AHEAD_M    30.0f     /* a helper speeds up only with this much room ahead */
#define MNV_ROOM_BEHIND_M   20.0f     /* ... and slows down only with nothing this close behind */
#define MNV_NEAR_M          25.0f     /* a car this close beside the requester may help */
#define MNV_PASSED_DB       6.0f      /* requester's signal this far below its peak: gone past it */
/* Distance from signal strength (free-space path loss, calibrated to the radio: RSSI_1M_DBM
 * at 1 m, falling 20 dB per tenfold distance). Rough: 1.5 dB of noise is about +-20%, and a
 * real road adds reflections and blocking. Used only to hold a pass longer, never shorter. */
#define MNV_RSSI_1M_DBM     (-40.0f)
#define MNV_ONC_MAX         4         /* oncoming cars tracked at once */

struct manoeuvre {
    int off;                          /* experiment: no manoeuvres (driver -M) */
    int naive;                        /* experiment: move as soon as any car ACCEPTs (driver -N),
                                         to show why the own-sensor rule matters */
    /* requester */
    int want;                         /* lane wanted, -1 = none */
    uint32_t nonce;
    double asked_at, last_tx;
    int moving;
    /* helper */
    uint32_t helping;                 /* nonce of the request being helped, 0 = none */
    int help_act, help_from, help_to;
    double help_last;
    uint32_t last_counted;            /* last request counted as helped or refused */
    /* for the report */
    unsigned requests, accepts, rejects, reject_why[8], merges, cancels;
    unsigned helped, refused, stopped_helping;
    double first_ask_t, merged_t, first_accept_t;
    unsigned accepts_without_gap;     /* ACCEPTs heard while the own lidar saw no gap */
    /* overtaking: asking the oncoming lane */
    uint32_t pass_nonce;
    double pass_last_tx;
    unsigned pass_requests, pass_answers;
    /* overtaking: answering as a car coming the other way */
    uint32_t onc_nonce;               /* the request being answered */
    float onc_rssi, onc_max;          /* smoothed signal strength of the requester, its peak */
    int onc_gone;                     /* gone past the requester: stop answering */
    unsigned onc_answered, onc_cautioned;
    /* overtaking: replies to this car's PASS requests, grouped by the car that sent them */
    struct { uint32_t origin; float rssi, speed; double t; } onc[MNV_ONC_MAX];
    float first_onc_dist, first_onc_kmh, first_onc_meet_s;
    unsigned pass_room;               /* KEEP_ROOM replies from the car behind */
    /* overtaking: as the car behind an overtaker */
    uint32_t room_nonce;
    unsigned room_kept;
    /* requests to the cars behind (driver -Q): the plan, the one standing, the ones done */
    struct { double t; int what; float arg_m; } plan[8];
    int nplan, next_plan;
    struct relay_request req;         /* the standing request and its grouped replies */
    double req_last_tx;
    struct relay_request done[8];
    int ndone;
    /* requests from the car ahead: what this car answered */
    uint32_t ans_nonce;
    int ans_op, ans_code;
    float ans_arg;
    double ans_t;
    unsigned ans_accepts, ans_rejects;
    char ans_log[6][120];             /* the first answers, for the report */
    int nans_log;
};
/* driver -Q "T:kind:METRES,...": at T s send kind (keep | stop | follow) with METRES. */
int manoeuvre_plan(struct manoeuvre *mv, const char *spec);

void manoeuvre_init(struct manoeuvre *mv, int off);
/* A RELAY_T_MANOEUVRE message from another car. */
void manoeuvre_on_msg(struct manoeuvre *mv, struct driving *d, const struct car_sense *s,
                      relay_t *rl, const struct relay_msg *m, double t);
/* Once per vehicle update, after the warnings are taken in. */
void manoeuvre_update(struct manoeuvre *mv, struct driving *d, const struct car_sense *s,
                      relay_t *rl, double t);
void manoeuvre_report(const struct manoeuvre *mv);

#endif
