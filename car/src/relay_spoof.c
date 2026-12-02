/* relay_spoof: SECURITY TEST ONLY. A hacked car that forges Relay hazard warnings.
 *
 * It listens to the raw radio (/dev/radio), learns the current rotating id of the lead
 * car (the one whose beacon lists nobody ahead of it), then after DELAY seconds sends
 * forged "stopped object 15 m ahead of me" safety messages in the lead car's name, every
 * 100 ms for 2 s, bypassing relayd. Without the fleet key it cannot make a valid
 * signature: cars running relayd -k drop the forgeries; cars without signing brake.
 *
 * Usage: relay_spoof DELAY_S
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "carlink.h"
#include "relay.h"

int main(int argc, char **argv) {
    double delay = argc > 1 ? atof(argv[1]) : 3.0;
    setvbuf(stdout, NULL, _IOLBF, 0);
    int fd = open(CAR_DEV_RADIO, O_RDWR | O_NONBLOCK);
    if (fd == -1) { perror("relay_spoof: /dev/radio"); return 1; }
    uint64_t start = car_now_ns(), attack_at = start + (uint64_t)(delay * 1e9);
    uint32_t lead = 0;
    struct relay_env lead_env;
    static struct car_radio_frame f;
    unsigned sent = 0;
    for (;;) {
        ssize_t n;
        while ((n = read(fd, &f, sizeof f)) > 0) {          /* sniff beacons */
            struct relay_env e;
            if (f.len < sizeof e) continue;
            memcpy(&e, f.payload, sizeof e);
            if (e.magic != RELAY_MAGIC || e.type != RELAY_T_BEACON || e.hops) continue;
            uint8_t nahead = f.payload[sizeof e];            /* relay_beacon.n */
            if (nahead == 0 && e.gap_behind_dm > 0) { lead = e.origin; lead_env = e; }
        }
        if (n == 0 || (n == -1 && errno != EAGAIN && errno != EINTR)) break;   /* run over */
        uint64_t now = car_now_ns();
        if (now >= attack_at && lead && now < attack_at + 2000000000ull) {
            uint8_t frame[RELAY_FRAME_MAX];
            struct relay_env e = lead_env;                    /* pretend to be the lead car */
            e.urgency = RELAY_SAFETY; e.type = RELAY_T_HAZARD; e.maker = 0;
            e.msg_id = 0x7f000000u + sent; e.sender = lead; e.hops = 0; e.hop_limit = 8;
            e.len = sizeof(struct relay_hazard); e.age_us = 0; e.chain_dm = 0; e.chain_cars = 0;
            e.flags = RELAY_ENV_SIGNED;                       /* claims to be signed ... */
            struct relay_hazard hz = { HAZARD_STOPPED_OBJECT, 0, 150, 2200, 2200 };
            memcpy(frame, &e, sizeof e);
            memcpy(frame + sizeof e, &hz, sizeof hz);
            memset(frame + sizeof e + sizeof hz, 0xA5, RELAY_TAG_LEN);   /* ... with a guessed tag */
            if (write(fd, frame, sizeof e + sizeof hz + RELAY_TAG_LEN) > 0) sent++;
            if (sent == 1) printf("relay_spoof: forging hazard warnings as lead car %08x\n", lead);
        }
        usleep(100000);
    }
    printf("relay_spoof: forged %u warnings (lead car id %08x)\n", sent, lead);
    return 0;
}
