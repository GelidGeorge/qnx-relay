/* relay_selftest: checks librelay against a running relayd on this car.
 * Needs carlink and relayd running (no simulator needed).
 *   1. receive timeouts: 0 ms returns at once, 100 ms returns after ~100 ms
 *   2. send at each urgency, and the rules on who may send safety messages
 *      (run it as root and as an ordinary user: `on -u qnxuser ./relay_selftest`)
 *   3. reconnect: with -r, kills relayd, waits for it to come back (relay_guard restarts
 *      it), and checks that send and receive work again without reopening by hand
 * Exit status 0 = all passed.
 */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "carlink.h"
#include "relay_api.h"

static int fails;
#define CHECK(cond, ...) do { if (cond) printf("  ok    " __VA_ARGS__); \
                              else { printf("  FAIL  " __VA_ARGS__); fails++; } printf("\n"); } while (0)

int main(int argc, char **argv) {
    int test_restart = argc > 1 && strcmp(argv[1], "-r") == 0;
    relay_t *r = relay_open();
    if (!r) { perror("relay_open"); return 1; }
    relay_subscribe(r, MAKERA_T_ROAD_SURFACE, MAKERA_T_ROAD_SURFACE);
    struct relay_msg m;

    printf("receive timeouts\n");
    for (int want = 0; want <= 100; want += 100) {
        uint64_t t0 = car_now_ns();
        ssize_t n = relay_recv(r, &m, want);
        double ms = (car_now_ns() - t0) / 1e6;
        CHECK(n == -1 && errno == ETIMEDOUT && ms >= want * 0.9 && ms < want + 20,
              "timeout %d ms -> returned after %.1f ms (%s)", want, ms, n == -1 ? strerror(errno) : "got data");
    }

    printf("send\n");
    struct makera_road rep = { 80, 0, 0, 1 };
    CHECK(relay_send(r, MAKERA_T_ROAD_SURFACE, RELAY_MAKER_A, RELAY_NORMAL, 1, &rep, sizeof rep) == 0, "normal");
    CHECK(relay_send(r, MAKERA_T_MAP_TILE, RELAY_MAKER_A, RELAY_BULK, 0, &rep, sizeof rep) == 0, "bulk");
    struct relay_hazard hz = { .kind = HAZARD_STOPPED_OBJECT, .severity = SEVERITY_DANGER, .gap_dm = 300,
                               .closing_cms = 500, .origin_speed_cms = 2000, .lanes_blocked = 1 };
    if (geteuid() == 0)
        CHECK(relay_send_hazard(r, &hz) == 0, "safety hazard (root holds relay/safety)");
    else
        CHECK(relay_send_hazard(r, &hz) == -1 && errno == EPERM,
              "safety hazard refused for an ordinary user (EPERM: no relay/safety ability)");
    CHECK(relay_send(r, RELAY_T_HAZARD, 0, RELAY_NORMAL, 1, &rep, 1) == -1 && errno == EINVAL,
          "safety type at normal urgency rejected (EINVAL)");
    CHECK(relay_send(r, MAKERA_T_ROAD_SURFACE, RELAY_MAKER_A, RELAY_SAFETY, 1, &rep, sizeof rep) == -1 && errno == EINVAL,
          "car-maker type at safety urgency rejected (EINVAL)");
    CHECK(relay_send(r, RELAY_T_BEACON, 0, RELAY_NORMAL, 0, &rep, 1) == -1 && errno == EPERM,
          "apps may not send beacons (EPERM)");
    CHECK(relay_send(r, 0x8001, RELAY_MAKER_A, 7, 0, &rep, 1) == -1 && errno == EINVAL, "bad urgency rejected");

    if (test_restart) {
        printf("restart\n");
        system("slay -f relayd >/dev/null 2>&1");
        uint64_t t0 = car_now_ns();
        int ok = -1;
        for (int i = 0; i < 300 && ok != 0; i++) {           /* up to 3 s */
            usleep(10000);
            ok = relay_send(r, MAKERA_T_ROAD_SURFACE, RELAY_MAKER_A, RELAY_NORMAL, 1, &rep, sizeof rep);
        }
        double ms = (car_now_ns() - t0) / 1e6;
        CHECK(ok == 0, "send works again %.0f ms after relayd was killed (library reconnects: %u)", ms, relay_reconnects(r));
        uint64_t t1 = car_now_ns();
        ssize_t n = relay_recv(r, &m, 50);
        CHECK(n == -1 && errno == ETIMEDOUT, "receive works after restart (%.1f ms)", (car_now_ns() - t1) / 1e6);
    }
    printf("%s\n", fails ? "SOME TESTS FAILED" : "all passed");
    relay_close(r);
    return fails ? 1 : 0;
}
