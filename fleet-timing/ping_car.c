/* Fleet timing test: one car's side of the fleet timing test.
 * Talks UDP to the world simulator on the Mac (10.0.2.2:5555 from inside QEMU).
 *   TICK  from simulator -> reply STATE at once  (measures simulator<->car round trip)
 *   WARN  from simulator -> send WARN onward with hop+1 (simulator forwards it to the
 *         car behind; measures a warning rippling down the line)
 * Usage on the car:  ping_car <car_id> [simulator_ip]
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

enum { HELLO = 1, TICK = 2, STATE = 3, WARN = 4, BYE = 5 };
struct msg { uint32_t type, car, seq, hop; };

int main(int argc, char **argv) {
    uint32_t id = argc > 1 ? (uint32_t)atoi(argv[1]) : 1;
    const char *ip = argc > 2 ? argv[2] : "10.0.2.2";
    struct sched_param sp = { .sched_priority = 40 };
    if (sched_setscheduler(0, SCHED_FIFO, &sp) == -1) perror("sched_setscheduler");

    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in sim = { .sin_family = AF_INET, .sin_port = htons(5555) };
    inet_pton(AF_INET, ip, &sim.sin_addr);
    if (connect(s, (struct sockaddr *)&sim, sizeof sim) == -1) { perror("connect"); return 1; }

    struct msg m = { HELLO, id, 0, 0 };
    send(s, &m, sizeof m, 0);
    unsigned ticks = 0, warns = 0;
    for (;;) {
        if (recv(s, &m, sizeof m, 0) != sizeof m) continue;
        if (m.type == TICK) { m.type = STATE; m.car = id; send(s, &m, sizeof m, 0); ticks++; }
        else if (m.type == WARN) { m.car = id; m.hop++; send(s, &m, sizeof m, 0); warns++; }
        else if (m.type == BYE) break;
    }
    printf("car %u: %u ticks answered, %u warnings relayed\n", id, ticks, warns);
    return 0;
}
