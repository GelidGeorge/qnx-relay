/* advisor: the car's risk advisor, a small neural network in its own QNX process.
 *
 * Registers the name "relay-advisor" (name_attach) and answers each request from the driving
 * program with the risk of the car's situation, 0..1 (decide.h, struct advisor_msg), and,
 * when that is above 0.5, the fastest speed it would rate at 0.5 or below. The
 * model is a 5-8-1 network (tanh hidden layer, sigmoid output) trained on the simulator's
 * earlier runs by tools/train_advisor.py; its weights are compiled in (advisor_model.h).
 *
 * Runs at a LOW priority of its own (default 12). QNX message passing runs it at the
 * priority of whoever asks while it answers (priority inheritance), so the driving program
 * at 30 gets its answer at 30, and a busy app in between cannot delay it. If it crashes or
 * is late, the driving program's rules decide alone (it only ever adds caution).
 *
 * Usage: advisor [-p PRIORITY] [-I] [-v]
 *   -I  EXPERIMENT: no priority inheritance. After receiving each request the advisor puts
 *       itself back to its own priority before answering, as if its channel had
 *       _NTO_CHF_FIXED_PRIORITY, so any busier app above it delays the answer.
 */
#include <errno.h>
#include <pthread.h>
#include <math.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>

#include "decide.h"
#include "advisor_model.h"

static float infer(const float *f) {
    float out = ADV_B2;
    for (int j = 0; j < ADV_NH; j++) {
        float h = ADV_B1[j];
        for (int i = 0; i < ADVISOR_NIN; i++) h += ADV_W1[j][i] * f[i];
        out += ADV_W2[j] * tanhf(h);
    }
    return 1.0f / (1.0f + expf(-out));
}

static volatile sig_atomic_t stop;
static void on_term(int sig) { (void)sig; stop = 1; }

int main(int argc, char **argv) {
    int prio = 12, verbose = 0, fixed = 0, opt;
    while ((opt = getopt(argc, argv, "p:Iv")) != -1) {
        if (opt == 'p') prio = atoi(optarg);
        else if (opt == 'I') fixed = 1;
        else if (opt == 'v') verbose = 1;
        else { fprintf(stderr, "usage: advisor [-p PRIORITY] [-I] [-v]\n"); return 1; }
    }
    struct sched_param sp = { .sched_priority = prio };
    if (sched_setscheduler(0, SCHED_FIFO, &sp) == -1) perror("advisor: sched_setscheduler");
    signal(SIGTERM, on_term);
    name_attach_t *att = name_attach(NULL, ADVISOR_NAME, 0);
    if (!att) { perror("advisor: name_attach"); return 1; }

    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    uint32_t answered = 0, high = 0;
    uint64_t worst_cycles = 0;
    float worst_risk = 0;
    union { struct _pulse pulse; struct advisor_msg m; uint16_t type; } in;
    while (!stop) {
        rcvid_t rcvid = MsgReceive(att->chid, &in, sizeof in, NULL);
        if (rcvid == -1) { if (errno == EINTR) continue; perror("advisor: MsgReceive"); break; }
        if (rcvid == 0) {                                   /* a pulse: a client went away */
            if (in.pulse.code == _PULSE_CODE_DISCONNECT) ConnectDetach(in.pulse.scoid);
            continue;
        }
        if (in.type == _IO_CONNECT) { MsgReply(rcvid, EOK, NULL, 0); continue; }   /* name_open */
        if (in.type != ADVISOR_MSG_RISK || in.m.n != ADVISOR_NIN) { MsgError(rcvid, ENOSYS); continue; }
        if (fixed) pthread_setschedprio(pthread_self(), prio);   /* -I: drop the inherited priority */
        uint64_t c0 = ClockCycles();
        float r = infer(in.m.f), speed = -1;
        if (r > DECIDE_RISK_SLOW) {
            /* the fastest speed it would rate at or below the line, everything else unchanged
             * (in 0.5 m/s steps down from the car's speed now) */
            float f[ADVISOR_NIN];
            memcpy(f, in.m.f, sizeof f);
            for (float v = in.m.f[0] * 30.0f - 0.5f; ; v -= 0.5f) {
                if (v <= 0) { speed = 0; break; }
                f[0] = v / 30.0f;
                if (infer(f) <= DECIDE_RISK_SLOW) { speed = v; break; }
            }
        }
        uint64_t c = ClockCycles() - c0;
        struct advisor_reply rep = { .risk = r, .speed = speed, .infer_ns = (uint32_t)(c * 1000000000u / cps) };
        MsgReply(rcvid, EOK, &rep, sizeof rep);
        answered++;
        if (r > DECIDE_RISK_SLOW) high++;
        if (c > worst_cycles) worst_cycles = c;
        if (r > worst_risk) worst_risk = r;
        if (verbose && answered % 50 == 0) printf("advisor: risk %.2f\n", r);
    }
    printf("advisor: answered %u, risk above %.1f in %u, highest %.2f; worst model time %.1f us\n",
           answered, DECIDE_RISK_SLOW, high, worst_risk, worst_cycles * 1e6 / cps);
    name_detach(att, 0);
    return 0;
}
