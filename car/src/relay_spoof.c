/* relay_spoof: SECURITY TEST ONLY. A hacked car or roadside device attacking Relay.
 *
 * It listens to the raw radio (/dev/radio), bypassing relayd, and learns the current
 * rotating id of the lead car (the one whose beacon lists nobody ahead of it).
 *
 *   relay_spoof DELAY_S          FORGE: after DELAY_S seconds, send made-up "stopped
 *                                object 15 m ahead" safety messages in the lead car's
 *                                name, every 100 ms for 2 s, with a guessed signature.
 *   relay_spoof -w FILE          RECORD: save the first genuine signed hazard warning heard.
 *   relay_spoof -p FILE DELAY_S  REPLAY: after DELAY_S seconds, re-broadcast that recorded
 *                                warning (its signature is genuine) as if the lead car
 *                                were passing it on, every 100 ms for 2 s.
 *
 * Without the fleet key it cannot sign a new message, so forgeries are dropped by cars
 * running relayd -k. A replayed message carries a valid signature, but the signed send
 * time gives it away as old, so it is dropped too. Without signing, cars brake.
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
    const char *record = NULL, *replay = NULL;
    int opt;
    while ((opt = getopt(argc, argv, "w:p:")) != -1) {
        if (opt == 'w') record = optarg;
        else if (opt == 'p') replay = optarg;
        else { fprintf(stderr, "usage: relay_spoof [-w FILE | -p FILE] [DELAY_S]\n"); return 1; }
    }
    double delay = optind < argc ? atof(argv[optind]) : 3.0;
    setvbuf(stdout, NULL, _IOLBF, 0);

    uint8_t saved[RELAY_FRAME_MAX];
    size_t saved_len = 0;
    if (replay) {
        FILE *f = fopen(replay, "rb");
        if (!f || (saved_len = fread(saved, 1, sizeof saved, f)) < sizeof(struct relay_env)) {
            fprintf(stderr, "relay_spoof: no recording in %s\n", replay); return 1;
        }
        fclose(f);
    }

    int fd = open(CAR_DEV_RADIO, O_RDWR | O_NONBLOCK);
    if (fd == -1) { perror("relay_spoof: /dev/radio"); return 1; }
    uint64_t attack_at = car_now_ns() + (uint64_t)(delay * 1e9);
    uint32_t lead = 0;
    struct relay_env lead_env;
    static struct car_radio_frame f;
    unsigned sent = 0;
    for (;;) {
        ssize_t n;
        while ((n = read(fd, &f, sizeof f)) > 0) {
            struct relay_env e;
            if (f.len < sizeof e) continue;
            memcpy(&e, f.payload, sizeof e);
            if (e.magic != RELAY_MAGIC) continue;
            if (e.type == RELAY_T_BEACON && !e.hops) {                 /* who is in front? */
                uint8_t nahead = f.payload[sizeof e];                 /* relay_beacon.n */
                if (nahead == 0 && e.gap_behind_dm > 0) { lead = e.origin; lead_env = e; }
            } else if (record && e.type == RELAY_T_HAZARD && (e.flags & RELAY_ENV_SIGNED)) {
                FILE *out = fopen(record, "wb");
                if (out) { fwrite(f.payload, 1, f.len, out); fclose(out); }
                printf("relay_spoof: recorded a genuine signed warning (sent at %u ms)\n", e.time_ms);
                record = NULL;
            }
        }
        if (n == 0 || (n == -1 && errno != EAGAIN && errno != EINTR)) break;   /* run over */
        uint64_t now = car_now_ns();
        if (!record && !replay && optind >= argc) { usleep(100000); continue; }  /* recorder done */
        if (now >= attack_at && lead && now < attack_at + 2000000000ull && (replay || optind < argc)) {
            uint8_t frame[RELAY_FRAME_MAX];
            size_t len;
            if (replay) {
                /* genuine signed message; only the unsigned relay fields are changed, so it
                 * looks like the lead car passing it on from just ahead of itself */
                struct relay_env e;
                memcpy(frame, saved, saved_len);
                memcpy(&e, frame, sizeof e);
                e.sender = lead; e.hops = 1; e.chain_dm = 0; e.chain_cars = 0;
                e.gap_ahead_dm = lead_env.gap_ahead_dm; e.gap_behind_dm = lead_env.gap_behind_dm;
                memcpy(frame, &e, sizeof e);
                len = saved_len;
            } else {
                struct relay_env e = lead_env;                       /* pretend to be the lead car */
                e.urgency = RELAY_SAFETY; e.type = RELAY_T_HAZARD; e.maker = 0;
                e.msg_id = 0x7f000000u + sent; e.sender = lead; e.hops = 0; e.hop_limit = 8;
                e.len = sizeof(struct relay_hazard); e.age_us = 0; e.chain_dm = 0; e.chain_cars = 0;
                e.flags = RELAY_ENV_SIGNED;                          /* claims to be signed ... */
                struct relay_hazard hz = { .kind = HAZARD_STOPPED_OBJECT, .severity = SEVERITY_DANGER, .gap_dm = 150,
                                           .closing_cms = 2200, .origin_speed_cms = 2200, .lanes_blocked = 1 };
                memcpy(frame, &e, sizeof e);
                memcpy(frame + sizeof e, &hz, sizeof hz);
                memset(frame + sizeof e + sizeof hz, 0xA5, RELAY_TAG_LEN);   /* ... with a guessed tag */
                len = sizeof e + sizeof hz + RELAY_TAG_LEN;
            }
            if (write(fd, frame, len) > 0) sent++;
            if (sent == 1) printf("relay_spoof: %s hazard warnings as lead car %08x\n",
                                  replay ? "replaying recorded" : "forging", lead);
        }
        usleep(100000);
    }
    if (replay || optind < argc)
        printf("relay_spoof: %s %u warnings (lead car id %08x)\n", replay ? "replayed" : "forged", sent, lead);
    return 0;
}
