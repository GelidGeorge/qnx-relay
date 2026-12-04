/* busd: the codelab's message service, a QNX resource manager at /dev/bus.
 *
 * Every write() to /dev/bus is a QNX message from the client to this server. The kernel
 * runs the server thread that receives it at the CLIENT's priority (priority inheritance),
 * so a priority-30 safety app is served at 30 even though busd itself sits at 10.
 *
 * Usage: busd [-F] [-w WORK_US]
 *   -F          priority inheritance OFF (_NTO_CHF_FIXED_PRIORITY): every request is served
 *               at busd's own priority 10, whoever sent it (step 3 of the codelab)
 *   -w WORK_US  CPU time each message costs the server (default 1000: checking, signing)
 */
#include <errno.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/syspage.h>
#include <unistd.h>

#include "bus.h"

static char last[BUS_MSG_MAX + 2] = "(no message yet)\n";
static int urgent_ability = -1;
static unsigned work_us = 1000;
static unsigned long received, refused;

static void work(void) {                       /* stand-in for real work: burn work_us of CPU */
    uint64_t end = ClockCycles() + SYSPAGE_ENTRY(qtime)->cycles_per_sec * work_us / 1000000;
    while (ClockCycles() < end) { }
}

/* Does the client hold the ability "bus/urgent"? The kernel answers, not the client. */
static int may_send_urgent(resmgr_context_t *ctp) {
    struct _client_able able = { .ability = (uint32_t)urgent_ability };
    struct _client_info *info = NULL;
    int ok = urgent_ability >= 0 && iofunc_client_info_able(ctp, 0, &info, 0, &able, 1) == EOK &&
             !(info->flags & _NTO_CI_UNABLE);
    if (info) iofunc_client_info_ext_free(&info);
    return ok;
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb) {
    int r = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (r != EOK) return r;
    size_t n = _IO_WRITE_GET_NBYTES(msg);
    char text[BUS_MSG_MAX + 1];
    if (n == 0 || n > BUS_MSG_MAX) return EINVAL;
    if (resmgr_msgget(ctp, text, n, sizeof msg->i) != (ssize_t)n) return EFAULT;
    text[n] = 0;
    if (text[0] == '!' && !may_send_urgent(ctp)) { refused++; return EPERM; }
    work();                                    /* runs at the client's priority (inherited) */
    snprintf(last, sizeof last, "%.*s%s", (int)strcspn(text, "\n"), text, "\n");
    received++;
    _IO_SET_WRITE_NBYTES(ctp, n);
    return EOK;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb) {
    int r = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (r != EOK) return r;
    size_t len = strlen(last);
    if (ocb->offset >= (off_t)len) { _IO_SET_READ_NBYTES(ctp, 0); return EOK; }   /* end: cat stops */
    size_t n = len - (size_t)ocb->offset;
    if (n > msg->i.nbytes) n = msg->i.nbytes;
    resmgr_msgwrite(ctp, last + ocb->offset, n, 0);
    ocb->offset += n;
    _IO_SET_READ_NBYTES(ctp, n);
    return EOK;
}

int main(int argc, char **argv) {
    int fixed = 0, opt;
    while ((opt = getopt(argc, argv, "Fw:")) != -1) {
        if (opt == 'F') fixed = 1;
        else if (opt == 'w') work_us = (unsigned)atoi(optarg);
        else { fprintf(stderr, "usage: busd [-F] [-w WORK_US]\n"); return 1; }
    }
    /* busd's own priority is low: it only runs high while a high-priority client waits on it */
    struct sched_param sp = { .sched_priority = 10 };
    sched_setscheduler(0, SCHED_RR, &sp);

    /* a custom ability: root processes get it, ordinary users don't */
    urgent_ability = procmgr_ability_create(BUS_ABILITY, PROCMGR_ADN_ROOT);
    if (urgent_ability < 0) fprintf(stderr, "busd: cannot create ability %s\n", BUS_ABILITY);

    unsigned chflags = _NTO_CHF_DISCONNECT | _NTO_CHF_UNBLOCK;
    if (fixed) chflags |= _NTO_CHF_FIXED_PRIORITY;          /* inheritance off */
    int chid = ChannelCreate(chflags);
    dispatch_t *dpp = chid == -1 ? NULL : dispatch_create_channel(chid, DISPATCH_FLAG_NOLOCK);
    if (!dpp) { perror("busd: channel"); return 1; }

    static resmgr_connect_funcs_t cf;
    static resmgr_io_funcs_t iof;
    static iofunc_attr_t attr;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
    iof.write = io_write;
    iof.read = io_read;
    iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);
    if (resmgr_attach(dpp, NULL, BUS_PATH, _FTYPE_ANY, 0, &cf, &iof, &attr) == -1) {
        perror("busd: attach " BUS_PATH); return 1;
    }
    printf("busd: %s up, priority inheritance %s, %u us of work per message\n", BUS_PATH,
           fixed ? "OFF" : "on", work_us);
    fflush(stdout);

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        if (!(ctp = dispatch_block(ctp))) { perror("busd: dispatch_block"); return 1; }
        dispatch_handler(ctp);
    }
}
