/* carlink: the car's hardware link, as QNX resource managers.
 *
 * Presents /dev/vehicle/{sense,lidar,control} and /dev/radio (see include/carlink.h).
 * Behind them is the world simulator, reached over UDP (include/sim_wire.h).
 *
 * Threads:
 *   network thread  (SCHED_FIFO, high priority) receives simulator datagrams, stores
 *                   the latest vehicle update / lidar scan / radio frames, and sends a
 *                   pulse to the resource manager's own channel.
 *   dispatch thread serves open/read/write from clients. A read with nothing new is
 *                   not answered at once: the client stays blocked (no polling) until
 *                   the pulse arrives, then gets its reply. If the client is
 *                   interrupted, the unblock handler releases it with EINTR.
 *
 * Usage: carlink -i CAR_ID [-s SIM_IP] [-p NET_PRIORITY] [-R]
 *   -R: do not present /dev/radio; a real radio driver (radio_net) presents it instead
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

struct car_attr;
struct car_ocb;
#define IOFUNC_ATTR_T struct car_attr
#define IOFUNC_OCB_T  struct car_ocb
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#include "carlink.h"
#include "sim_wire.h"

enum dev { DEV_SENSE, DEV_LIDAR, DEV_CONTROL, DEV_RADIO, NDEV };
static const char *dev_path[NDEV] = { CAR_DEV_SENSE, CAR_DEV_LIDAR, CAR_DEV_CONTROL, CAR_DEV_RADIO };

struct car_attr { iofunc_attr_t a; int dev; };
struct car_ocb  { iofunc_ocb_t o; uint32_t last; };   /* last item this open file was given */

/* ---- shared state, written by the network thread, read by the dispatch thread ---- */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static struct car_sense sense;          /* latest vehicle update; seq 0 = none yet */
static struct car_lidar lidar;          /* latest scan; scan_seq 0 = none yet */
static struct car_radio_frame ring[CAR_RADIO_RING];
static uint32_t ring_count;             /* frames received so far; frame i is ring[(i-1) % N] */
static int ended;                       /* simulator said BYE */
static struct sim_welcome welcome;
static int have_welcome;
static int16_t lane_y_cm[SIM_MAX_LANES];
static int8_t lane_dir[SIM_MAX_LANES];

/* statistics */
static uint32_t ctl_written, ctl_late, ctl_last_seq, radio_tx, radio_dropped_readers;

static int sock = -1;
static uint16_t car_id = 1;
static int wake_coid = -1, wake_code = -1;

/* ---- clients waiting for data (deferred replies) ---- */
#define MAX_WAIT 32
static struct waiter { rcvid_t rcvid; struct car_ocb *ocb; size_t nbytes; } waiters[MAX_WAIT];
static int nwait;

static uint64_t now_ns(void) { return car_now_ns(); }

static void sim_send(uint8_t type, uint32_t seq, const void *body, uint16_t len) {
    uint8_t buf[sizeof(struct sim_hdr) + sizeof(struct sim_radio) + CAR_RADIO_MAX];
    struct sim_hdr h = { SIM_MAGIC, SIM_VERSION, type, car_id, len, seq, 0, sense.t_ns };
    memcpy(buf, &h, sizeof h);
    if (len) memcpy(buf + sizeof h, body, len);
    send(sock, buf, sizeof h + len, 0);
}

/* Try to answer a read now. Returns 1 if replied, 0 if the client must wait. Holds mu. */
static int try_reply(rcvid_t rcvid, struct car_ocb *ocb, size_t nbytes) {
    switch (ocb->o.attr->dev) {
    case DEV_SENSE:
        if (sense.seq <= ocb->last) return 0;
        ocb->last = sense.seq;
        MsgReply(rcvid, nbytes < sizeof sense ? nbytes : sizeof sense, &sense,
                 nbytes < sizeof sense ? nbytes : sizeof sense);
        return 1;
    case DEV_LIDAR: {
        if (lidar.scan_seq <= ocb->last) return 0;
        ocb->last = lidar.scan_seq;
        size_t n = __builtin_offsetof(struct car_lidar, range_cm) + lidar.beams * sizeof(uint16_t);
        if (n > nbytes) n = nbytes;
        MsgReply(rcvid, n, &lidar, n);
        return 1;
    }
    case DEV_RADIO: {
        if (ring_count <= ocb->last) return 0;
        if (ring_count - ocb->last > CAR_RADIO_RING) {      /* reader fell behind: skip ahead */
            radio_dropped_readers++;
            ocb->last = ring_count - CAR_RADIO_RING;
        }
        struct car_radio_frame *f = &ring[ocb->last % CAR_RADIO_RING];   /* frame ocb->last+1 */
        ocb->last++;
        size_t n = CAR_RADIO_HDR_LEN + f->len;
        if (n > nbytes) n = nbytes;
        MsgReply(rcvid, n, f, n);
        return 1;
    }
    }
    MsgError(rcvid, EBADF);
    return 1;
}

/* Pulse from the network thread: answer every waiting client that now has data. */
static int on_wake(message_context_t *ctp, int code, unsigned flags, void *handle) {
    pthread_mutex_lock(&mu);
    int j = 0;
    for (int i = 0; i < nwait; i++) {
        struct waiter *w = &waiters[i];
        if (try_reply(w->rcvid, w->ocb, w->nbytes)) continue;
        if (ended) { MsgReply(w->rcvid, 0, NULL, 0); continue; }   /* end of file */
        waiters[j++] = *w;
    }
    nwait = j;
    int done = ended;
    pthread_mutex_unlock(&mu);
    if (done) {
        printf("carlink %u: run over. controls written %u, late %u (decision missed its tick), "
               "radio sent %u, radio frames received %u\n",
               car_id, ctl_written, ctl_late, radio_tx, ring_count);
        fflush(stdout);
        usleep(200000);          /* let clients see end of file before the devices vanish */
        exit(0);
    }
    return 0;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, struct car_ocb *ocb) {
    int nonblock = 0;
    int st = iofunc_read_verify(ctp, msg, &ocb->o, &nonblock);
    if (st != EOK) return st;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    if (ocb->o.attr->dev == DEV_CONTROL) return EBADF;
    pthread_mutex_lock(&mu);
    if (try_reply(ctp->rcvid, ocb, msg->i.nbytes)) { pthread_mutex_unlock(&mu); return _RESMGR_NOREPLY; }
    if (ended) { pthread_mutex_unlock(&mu); return _RESMGR_NPARTS(0); }
    if (nonblock) { pthread_mutex_unlock(&mu); return EAGAIN; }
    if (nwait == MAX_WAIT) { pthread_mutex_unlock(&mu); return EBUSY; }
    waiters[nwait++] = (struct waiter){ ctp->rcvid, ocb, msg->i.nbytes };
    pthread_mutex_unlock(&mu);
    return _RESMGR_NOREPLY;              /* client stays blocked until data arrives */
}

static int io_unblock(resmgr_context_t *ctp, io_pulse_t *msg, struct car_ocb *ocb) {
    /* the kernel's unblock pulse carries the rcvid of the client that gave up waiting */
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

static int io_close_ocb(resmgr_context_t *ctp, void *reserved, struct car_ocb *ocb) {
    pthread_mutex_lock(&mu);
    for (int i = 0; i < nwait; i++)
        if (waiters[i].ocb == ocb) waiters[i--] = waiters[--nwait];
    pthread_mutex_unlock(&mu);
    return iofunc_close_ocb_default(ctp, reserved, &ocb->o);
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, struct car_ocb *ocb) {
    int st = iofunc_write_verify(ctp, msg, &ocb->o, NULL);
    if (st != EOK) return st;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    size_t n = _IO_WRITE_GET_NBYTES(msg);
    uint8_t buf[sizeof(struct sim_radio) + CAR_RADIO_MAX];

    switch (ocb->o.attr->dev) {
    case DEV_CONTROL: {
        struct car_control c;
        if (n != sizeof c) return EINVAL;
        if (resmgr_msgget(ctp, &c, n, sizeof msg->i) != (ssize_t)n) return EFAULT;
        struct sim_control w = { c.accel_cmd, c.target_lane, c.flags, 0, c.sense_seq };
        sim_send(SIM_CONTROL, c.sense_seq, &w, sizeof w);
        pthread_mutex_lock(&mu);
        ctl_written++;
        if (c.sense_seq != sense.seq) ctl_late++;      /* a newer update already arrived */
        ctl_last_seq = c.sense_seq;
        pthread_mutex_unlock(&mu);
        break;
    }
    case DEV_RADIO: {
        if (n == 0 || n > CAR_RADIO_MAX) return EINVAL;
        struct sim_radio r = { 0, (uint16_t)n };
        memcpy(buf, &r, sizeof r);
        if (resmgr_msgget(ctp, buf + sizeof r, n, sizeof msg->i) != (ssize_t)n) return EFAULT;
        sim_send(SIM_RADIO_TX, 0, buf, (uint16_t)(sizeof r + n));
        pthread_mutex_lock(&mu); radio_tx++; pthread_mutex_unlock(&mu);
        break;
    }
    default:
        return EBADF;
    }
    _IO_SET_WRITE_NBYTES(ctp, n);
    return EOK;
}

static void *net_thread(void *arg) {
    uint8_t buf[2048];
    uint64_t last_hello = 0;
    struct timeval tv = { 1, 0 };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    for (;;) {
        if (!have_welcome && now_ns() - last_hello > 1000000000ull) {
            sim_send(SIM_HELLO, 0, NULL, 0);
            last_hello = now_ns();
        }
        ssize_t n = recv(sock, buf, sizeof buf, 0);
        if (n == -1 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            /* e.g. ECONNREFUSED once the simulator has closed: never retry in a tight loop
             * at this thread's high priority, or nothing below it on the car runs again */
            usleep(10000);
            continue;
        }
        if (n < (ssize_t)sizeof(struct sim_hdr)) continue;
        struct sim_hdr h;
        memcpy(&h, buf, sizeof h);
        if (h.magic != SIM_MAGIC || h.version != SIM_VERSION || n < (ssize_t)(sizeof h + h.len)) continue;
        const uint8_t *body = buf + sizeof h;
        uint64_t rx = now_ns();

        pthread_mutex_lock(&mu);
        switch (h.type) {
        case SIM_WELCOME:
            memcpy(&welcome, body, sizeof welcome);
            if (welcome.lanes > SIM_MAX_LANES) welcome.lanes = SIM_MAX_LANES;
            memset(lane_y_cm, 0, sizeof lane_y_cm);
            if (h.len >= sizeof welcome + welcome.lanes * sizeof(int16_t))
                memcpy(lane_y_cm, body + sizeof welcome, welcome.lanes * sizeof(int16_t));
            for (int i = 0; i < SIM_MAX_LANES; i++) lane_dir[i] = 1;
            if (h.len >= sizeof welcome + welcome.lanes * (sizeof(int16_t) + 1))
                memcpy(lane_dir, body + sizeof welcome + welcome.lanes * sizeof(int16_t), welcome.lanes);
            have_welcome = 1;
            break;
        case SIM_SENSE: {
            struct sim_sense s;
            memcpy(&s, body, sizeof s);
            if (s.beams) {
                uint16_t nb = s.beams > CAR_MAX_BEAMS ? CAR_MAX_BEAMS : s.beams;
                lidar.scan_seq++;
                lidar.t_ns = h.t_ns;
                lidar.beams = nb;
                lidar.max_range_cm = s.max_range_cm;
                memcpy(lidar.range_cm, body + sizeof s, nb * sizeof(uint16_t));
            }
            sense = (struct car_sense){
                .seq = h.seq, .scan_seq = lidar.scan_seq, .t_ns = h.t_ns, .rx_mono_ns = rx,
                .speed = s.speed, .accel = s.accel, .lane = s.lane,
                .crashed = (s.flags & SIM_SENSE_CRASHED) != 0, .lanes = welcome.lanes,
                .car_length_cm = welcome.car_length_cm, .car_width_cm = welcome.car_width_cm,
                .lidar_max_cm = s.max_range_cm, .westbound = (s.flags & SIM_SENSE_WESTBOUND) != 0,
                .shoulder_lane = welcome.shoulder_lane, .jolt = (s.flags & SIM_SENSE_JOLT) != 0,
                .broken_down = (s.flags & SIM_SENSE_BROKEN_DOWN) != 0,
            };
            memcpy(sense.lane_y_cm, lane_y_cm, sizeof lane_y_cm);
            memcpy(sense.lane_dir, lane_dir, sizeof lane_dir);
            break;
        }
        case SIM_RADIO_RX: {
            struct sim_radio r;
            memcpy(&r, body, sizeof r);
            struct car_radio_frame *f = &ring[ring_count % CAR_RADIO_RING];
            f->index = ring_count + 1;
            f->rssi_dbm = r.rssi_dbm;
            f->len = r.len > CAR_RADIO_MAX ? CAR_RADIO_MAX : r.len;
            f->t_ns = h.t_ns;
            f->rx_mono_ns = rx;
            memcpy(f->payload, body + sizeof r, f->len);
            ring_count++;
            break;
        }
        case SIM_BYE:
            ended = 1;
            break;
        }
        int over = ended;
        pthread_mutex_unlock(&mu);
        if (h.type != SIM_WELCOME)
            MsgSendPulse(wake_coid, -1, wake_code, 0);   /* -1: at this thread's priority */
        if (over) return NULL;                           /* run over: main thread exits */
    }
    return NULL;
}

static IOFUNC_OCB_T *ocb_calloc(resmgr_context_t *ctp, IOFUNC_ATTR_T *attr) { return calloc(1, sizeof(struct car_ocb)); }
static void ocb_free(IOFUNC_OCB_T *ocb) { free(ocb); }

int main(int argc, char **argv) {
    const char *sim_ip = "10.0.2.2";
    int net_prio = 50, no_radio = 0;
    int opt;
    while ((opt = getopt(argc, argv, "i:s:p:R")) != -1) {
        if (opt == 'i') car_id = (uint16_t)atoi(optarg);
        else if (opt == 's') sim_ip = optarg;
        else if (opt == 'p') net_prio = atoi(optarg);
        else if (opt == 'R') no_radio = 1;
        else { fprintf(stderr, "usage: carlink -i CAR_ID [-s SIM_IP] [-p NET_PRIORITY] [-R]\n"); return 1; }
    }

    sock = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons(SIM_PORT) };
    inet_pton(AF_INET, sim_ip, &sa.sin_addr);
    if (connect(sock, (struct sockaddr *)&sa, sizeof sa) == -1) { perror("connect"); return 1; }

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
    static struct car_attr attr[NDEV];
    resmgr_attr_t rattr = { .nparts_max = 2, .msg_max_size = 2048 };
    for (int d = 0; d < NDEV; d++) {
        if (d == DEV_RADIO && no_radio) continue;
        /* sensors: anyone may read. The car's controls and the raw radio: root only, so a
         * car maker's app (an ordinary user) can neither drive the car nor talk past relayd */
        mode_t mode = (d == DEV_CONTROL) ? 0200 : (d == DEV_RADIO) ? 0600 : 0444;
        iofunc_attr_init(&attr[d].a, S_IFCHR | mode, NULL, NULL);
        attr[d].a.mount = &mount;
        attr[d].dev = d;
        if (resmgr_attach(dpp, &rattr, dev_path[d], _FTYPE_ANY, 0, &cf, &iof, &attr[d]) == -1) {
            perror(dev_path[d]);
            return 1;
        }
    }
    wake_code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_wake, NULL);
    wake_coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
    if (wake_code == -1 || wake_coid == -1) { perror("pulse setup"); return 1; }

    pthread_attr_t ta;
    pthread_attr_init(&ta);
    pthread_attr_setinheritsched(&ta, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&ta, SCHED_FIFO);
    struct sched_param sp = { .sched_priority = net_prio };
    pthread_attr_setschedparam(&ta, &sp);
    pthread_t tid;
    if (pthread_create(&tid, &ta, net_thread, NULL) != 0) { perror("net thread"); return 1; }
    pthread_setname_np(tid, "carlink-net");

    printf("carlink %u: devices up%s, simulator at %s:%d\n", car_id, no_radio ? " (no /dev/radio: -R)" : "", sim_ip, SIM_PORT);
    fflush(stdout);
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        if (!(ctp = dispatch_block(ctp))) { perror("dispatch_block"); return 1; }
        dispatch_handler(ctp);
    }
}
