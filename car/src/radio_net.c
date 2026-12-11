/* radio_net: /dev/radio on a real network interface, as a QNX resource manager.
 *
 * The same device as carlink's /dev/radio (include/carlink.h), so relayd does not change,
 * but the frames go through QNX's own network stack (io-sock) and a real network
 * interface instead of the world simulator:
 *   write: one frame, sent as one UDP broadcast datagram on the interface's subnet
 *   read:  struct car_radio_frame (header + payload); every open file sees every frame
 *          (up to CAR_RADIO_RING behind); a read with nothing new blocks, no polling
 *
 * On the virtual test bench the interface is each car's second network card, joined to
 * the other cars by tools/radio_air.py. On hardware it is the car's radio card (a Wi-Fi
 * or 802.11p card, which the network stack presents as an interface), unchanged.
 *
 * Signal strength: a plain network interface does not report it, so rssi_dbm is 0,
 * which means "unknown" to relayd and the apps.
 *
 * Threads:
 *   rx thread       (SCHED_FIFO, -p priority) blocks in recvfrom, stores the frame,
 *                   pulses the resource manager's own channel
 *   dispatch thread serves open/read/write; blocked readers get their reply on the pulse
 *
 * Usage: radio_net -a OWN_IP [-b BROADCAST_IP] [-u UDP_PORT] [-p RX_PRIORITY]
 *   carlink must then run with -R so it does not present /dev/radio itself.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

struct rn_ocb;
#define IOFUNC_OCB_T struct rn_ocb
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#include "carlink.h"

#define RADIO_NET_PORT 4711

struct rn_ocb { iofunc_ocb_t o; uint32_t last; };   /* last frame this open file was given */

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static struct car_radio_frame ring[CAR_RADIO_RING];
static uint32_t ring_count;              /* frames received so far */
static uint32_t tx_frames, tx_errors, rx_own, readers_behind;

static int sock = -1;
static struct sockaddr_in bcast;
static struct in_addr own_addr;
static int wake_coid = -1, wake_code = -1;

#define MAX_WAIT 32
static struct waiter { rcvid_t rcvid; struct rn_ocb *ocb; size_t nbytes; } waiters[MAX_WAIT];
static int nwait;

/* Answer a read now if there is a frame. Returns 1 if replied. Holds mu. */
static int try_reply(rcvid_t rcvid, struct rn_ocb *ocb, size_t nbytes) {
    if (ring_count <= ocb->last) return 0;
    if (ring_count - ocb->last > CAR_RADIO_RING) {          /* reader fell behind: skip ahead */
        readers_behind++;
        ocb->last = ring_count - CAR_RADIO_RING;
    }
    struct car_radio_frame *f = &ring[ocb->last % CAR_RADIO_RING];
    ocb->last++;
    size_t n = CAR_RADIO_HDR_LEN + f->len;
    if (n > nbytes) n = nbytes;
    MsgReply(rcvid, n, f, n);
    return 1;
}

static int on_wake(message_context_t *ctp, int code, unsigned flags, void *handle) {
    pthread_mutex_lock(&mu);
    int j = 0;
    for (int i = 0; i < nwait; i++)
        if (!try_reply(waiters[i].rcvid, waiters[i].ocb, waiters[i].nbytes)) waiters[j++] = waiters[i];
    nwait = j;
    pthread_mutex_unlock(&mu);
    return 0;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, struct rn_ocb *ocb) {
    int nonblock = 0;
    int st = iofunc_read_verify(ctp, msg, &ocb->o, &nonblock);
    if (st != EOK) return st;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    pthread_mutex_lock(&mu);
    if (try_reply(ctp->rcvid, ocb, msg->i.nbytes)) { pthread_mutex_unlock(&mu); return _RESMGR_NOREPLY; }
    if (nonblock) { pthread_mutex_unlock(&mu); return EAGAIN; }
    if (nwait == MAX_WAIT) { pthread_mutex_unlock(&mu); return EBUSY; }
    waiters[nwait++] = (struct waiter){ ctp->rcvid, ocb, msg->i.nbytes };
    pthread_mutex_unlock(&mu);
    return _RESMGR_NOREPLY;                  /* client stays blocked until a frame arrives */
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, struct rn_ocb *ocb) {
    int st = iofunc_write_verify(ctp, msg, &ocb->o, NULL);
    if (st != EOK) return st;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    size_t n = _IO_WRITE_GET_NBYTES(msg);
    if (n == 0 || n > CAR_RADIO_MAX) return EINVAL;
    uint8_t buf[CAR_RADIO_MAX];
    if (resmgr_msgget(ctp, buf, n, sizeof msg->i) != (ssize_t)n) return EFAULT;
    /* sent in the writer's own call: relayd's priority carries through to here */
    ssize_t w = sendto(sock, buf, n, 0, (struct sockaddr *)&bcast, sizeof bcast);
    pthread_mutex_lock(&mu);
    if (w == (ssize_t)n) tx_frames++; else tx_errors++;
    pthread_mutex_unlock(&mu);
    if (w != (ssize_t)n) return errno ? errno : EIO;
    _IO_SET_WRITE_NBYTES(ctp, n);
    return EOK;
}

static int io_unblock(resmgr_context_t *ctp, io_pulse_t *msg, struct rn_ocb *ocb) {
    rcvid_t who = msg ? (rcvid_t)msg->value.sival_long : ctp->rcvid;
    pthread_mutex_lock(&mu);
    for (int i = 0; i < nwait; i++) {
        if (waiters[i].rcvid == who || waiters[i].rcvid == ctp->rcvid) {
            rcvid_t id = waiters[i].rcvid;
            waiters[i] = waiters[--nwait];
            MsgError(id, EINTR);
            break;
        }
    }
    pthread_mutex_unlock(&mu);
    return _RESMGR_NOREPLY;
}

static int io_close_ocb(resmgr_context_t *ctp, void *reserved, struct rn_ocb *ocb) {
    pthread_mutex_lock(&mu);
    for (int i = 0; i < nwait; i++)
        if (waiters[i].ocb == ocb) waiters[i--] = waiters[--nwait];
    pthread_mutex_unlock(&mu);
    return iofunc_close_ocb_default(ctp, reserved, &ocb->o);
}

static void *rx_thread(void *arg) {
    uint8_t buf[CAR_RADIO_MAX + 1];
    for (;;) {
        struct sockaddr_in from;
        socklen_t fl = sizeof from;
        ssize_t n = recvfrom(sock, buf, sizeof buf, 0, (struct sockaddr *)&from, &fl);
        if (n <= 0 || n > CAR_RADIO_MAX) continue;
        uint64_t rx = car_now_ns();
        pthread_mutex_lock(&mu);
        if (from.sin_addr.s_addr == own_addr.s_addr) {     /* our own broadcast, looped back */
            rx_own++;
            pthread_mutex_unlock(&mu);
            continue;
        }
        struct car_radio_frame *f = &ring[ring_count % CAR_RADIO_RING];
        f->index = ring_count + 1;
        f->rssi_dbm = 0;                                   /* unknown on a plain interface */
        f->len = (uint16_t)n;
        f->t_ns = 0;
        f->rx_mono_ns = rx;
        memcpy(f->payload, buf, (size_t)n);
        ring_count++;
        pthread_mutex_unlock(&mu);
        MsgSendPulse(wake_coid, -1, wake_code, 0);         /* -1: at this thread's priority */
    }
    return NULL;
}

static IOFUNC_OCB_T *ocb_calloc(resmgr_context_t *ctp, iofunc_attr_t *attr) { return calloc(1, sizeof(struct rn_ocb)); }
static void ocb_free(IOFUNC_OCB_T *ocb) { free(ocb); }

int main(int argc, char **argv) {
    const char *own = NULL, *bc = NULL;
    int port = RADIO_NET_PORT, prio = 50, opt;
    while ((opt = getopt(argc, argv, "a:b:u:p:")) != -1) {
        if (opt == 'a') own = optarg;
        else if (opt == 'b') bc = optarg;
        else if (opt == 'u') port = atoi(optarg);
        else if (opt == 'p') prio = atoi(optarg);
        else own = NULL, optind = argc;
    }
    if (!own || inet_pton(AF_INET, own, &own_addr) != 1) {
        fprintf(stderr, "usage: radio_net -a OWN_IP [-b BROADCAST_IP] [-u UDP_PORT] [-p RX_PRIORITY]\n");
        return 1;
    }
    bcast = (struct sockaddr_in){ .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
    if (bc) inet_pton(AF_INET, bc, &bcast.sin_addr);
    else bcast.sin_addr.s_addr = own_addr.s_addr | htonl(0xffu);   /* x.y.z.255 (a /24) */

    sock = socket(AF_INET, SOCK_DGRAM, 0);
    int on = 1;
    if (sock == -1 || setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &on, sizeof on) == -1 ||
        setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on) == -1) { perror("radio_net: socket"); return 1; }
    struct sockaddr_in me = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (bind(sock, (struct sockaddr *)&me, sizeof me) == -1) { perror("radio_net: bind"); return 1; }

    dispatch_t *dpp = dispatch_create();
    if (!dpp) { perror("dispatch_create"); return 1; }
    static resmgr_connect_funcs_t cf;
    static resmgr_io_funcs_t iof;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
    iof.read = io_read;
    iof.write = io_write;
    iof.unblock = io_unblock;
    iof.close_ocb = io_close_ocb;
    static iofunc_funcs_t ocb_funcs = { .nfuncs = _IOFUNC_NFUNCS, .ocb_calloc = ocb_calloc, .ocb_free = ocb_free };
    static iofunc_mount_t mount = { .funcs = &ocb_funcs };
    static iofunc_attr_t attr;
    iofunc_attr_init(&attr, S_IFCHR | 0600, NULL, NULL);   /* the raw radio: root only, as in carlink */
    attr.mount = &mount;
    resmgr_attr_t rattr = { .nparts_max = 2, .msg_max_size = 2048 };
    if (resmgr_attach(dpp, &rattr, CAR_DEV_RADIO, _FTYPE_ANY, 0, &cf, &iof, &attr) == -1) {
        perror(CAR_DEV_RADIO);
        return 1;
    }
    wake_code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_wake, NULL);
    wake_coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
    if (wake_code == -1 || wake_coid == -1) { perror("pulse setup"); return 1; }

    pthread_attr_t ta;
    pthread_attr_init(&ta);
    pthread_attr_setinheritsched(&ta, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&ta, SCHED_FIFO);
    struct sched_param sp = { .sched_priority = prio };
    pthread_attr_setschedparam(&ta, &sp);
    pthread_t tid;
    if (pthread_create(&tid, &ta, rx_thread, NULL) != 0) { perror("rx thread"); return 1; }
    pthread_setname_np(tid, "radio-net-rx");

    char b[INET_ADDRSTRLEN];
    printf("radio_net: /dev/radio on %s, broadcast %s:%d\n", own, inet_ntop(AF_INET, &bcast.sin_addr, b, sizeof b), port);
    fflush(stdout);
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        if (!(ctp = dispatch_block(ctp))) { perror("dispatch_block"); return 1; }
        dispatch_handler(ctp);
    }
}
