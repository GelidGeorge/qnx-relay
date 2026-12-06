/* Decision layer: what this car does with requests from other cars, and how careful it is.
 *
 * Two modules, one rule between them:
 *
 *   rules     (decide.c, in the driving program) hard limits from this car's own sensors:
 *             never closer than it can stop from, never faster than it can stop from within
 *             what it sees, never braking hard with someone close behind. Final say.
 *   advisor   (advisor.c, a separate QNX process) a small neural network that scores the
 *             risk of the car's situation from 0 to 1. It was trained on the simulator's
 *             earlier runs (tools/train_advisor.py), learning which situations ended in a
 *             crash within 3 s. Weights: advisor_model.h.
 *
 *   The rule between them: the advisor can only make the car MORE careful (a bigger gap, a
 *   lower speed, a REJECT RISK), never less. When it rates the risk above 0.5 it also says
 *   the fastest speed it would rate at 0.5 or below, and the car holds to that. If it is late or not running, the rules
 *   decide alone. So a wrong or missing model costs time, never safety.
 *
 * How the two talk: QNX message passing. The driving program sends the advisor the car's
 * situation (MsgSend to the name "relay-advisor") ten times a second, with a 2 ms kernel
 * timeout (TimerTimeout). The advisor runs at a low priority of its own; while it answers
 * the driving program, QNX runs it at the driving program's priority (priority inheritance),
 * so no other app can hold the answer up.
 *
 * Requests from the car ahead (relay.h, MNV_KEEP_GAP / MNV_STOP / MNV_FOLLOW): each car
 * behind the requester in its lane decides for itself and answers ACCEPT (with the gap it
 * keeps, or the distance to its own stop point) or REJECT (with why). The requester sees
 * every answer, grouped by car (relay_request_*, relay_api.h).
 */
#ifndef DECIDE_H
#define DECIDE_H
#include <stdint.h>
#include "carlink.h"
#include "driving.h"

#define DECIDE_MARGIN_S     0.6f      /* rule: gap at least speed x (reaction + this) ... */
#define DECIDE_MARGIN_M     3.0f      /* ... plus this */
#define DECIDE_HOLD_S       2.0       /* an accepted request lasts this long after the last copy */
#define DECIDE_RISK_SLOW    0.5f      /* advisor risk above this: slow to the speed the car can
                                         stop from within what it sees (caution) */
#define DECIDE_RISK_REJECT  0.7f      /* ... above this: refuse to join a convoy */
#define ADVISOR_PERIOD_S    0.1       /* ask the advisor this often */
#define ADVISOR_TIMEOUT_NS  2000000u  /* and give it this long to answer */

/* The advisor's inputs, scaled as in training (tools/train_advisor.py). */
#define ADVISOR_NIN 5
void decide_features(const struct driving *d, float v, float lidar_range_m, float f[ADVISOR_NIN]);

/* Rules: the smallest gap (m) this car may keep at speed v. */
float decide_min_gap(const struct driving *d, float v);

/* What this car answers to a request, from its own sensors and the advisor's risk.
 * In: what (MNV_KEEP_GAP / MNV_STOP / MNV_FOLLOW), arg_m (gap, or the requester's stop point
 * ahead of its front bumper), req_v (the requester's speed), dist_m (this car's front bumper
 * to the requester's, from Relay), between (cars in between).
 * Out: *act (MNV_ACT_*) and *arg_m_out on ACCEPT, *why (MNV_R_*) on REJECT.
 * Returns 1 = ACCEPT, 0 = REJECT. On ACCEPT it also applies the request to `d`. */
int decide_request(struct driving *d, const struct car_sense *s, double t, int what, float arg_m,
                   float req_v, float dist_m, int between, int *act, float *arg_m_out, int *why);

/* The advisor's latest answer, applied (only ever more careful): above DECIDE_RISK_SLOW
 * the car holds to the advisor's speed (never above what it would drive anyway). */
void decide_risk(struct driving *d, double t, float risk, float speed);

/* Client for the advisor process (QNX message passing). */
struct advisor_link {
    int coid;                         /* -1: not connected */
    double next_t, retry_t;
    uint32_t asked, answered, late, replies, worst_us;   /* answered: in time; replies: all */
    uint64_t sum_us, sum_infer_ns;
};
void advisor_init(struct advisor_link *a);
/* Ask for the risk of features f; returns 0..1 (and *speed), or -1 if late or gone. */
float advisor_ask(struct advisor_link *a, const float f[ADVISOR_NIN], double t, float *speed);
void advisor_report(const struct advisor_link *a);

/* The message the driving program sends the advisor, and its reply. */
#define ADVISOR_NAME "relay-advisor"
struct advisor_msg   { uint16_t type; uint16_t n; float f[ADVISOR_NIN]; };
struct advisor_reply {
    float risk;               /* 0..1 at the car's speed now */
    float speed;              /* the fastest speed (m/s) the model rates at or below
                                 DECIDE_RISK_SLOW, other inputs unchanged; -1 = no limit */
    uint32_t infer_ns;
};
#define ADVISOR_MSG_RISK 0x0300u    /* above _IO_MAX: not an I/O message */

#endif
