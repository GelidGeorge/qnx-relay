/* Message format between the world simulator (host) and each QNX car.
 * Mirrors sim/wire.py; keep the two in step. Little-endian, one UDP datagram each:
 * header (24 bytes) + body.
 *   car -> sim : HELLO, CONTROL, RADIO_TX
 *   sim -> car : WELCOME, SENSE, RADIO_RX, BYE
 * The simulator plays the physical world only (physics, sensors, radio channel);
 * every driving decision is made on the car.
 */
#ifndef RELAY_WIRE_H
#define RELAY_WIRE_H
#include <stdint.h>

#define RL_MAGIC    0x4C52u     /* bytes 'R','L' */
#define RL_VERSION  1u
#define RL_PORT     5555

enum rl_type { RL_HELLO = 1, RL_WELCOME, RL_SENSE, RL_CONTROL, RL_RADIO_TX, RL_RADIO_RX, RL_BYE };

struct __attribute__((packed)) rl_hdr {
    uint16_t magic;
    uint8_t  version;
    uint8_t  type;
    uint16_t car;
    uint16_t len;       /* body length in bytes */
    uint32_t seq;
    uint32_t reserved;
    uint64_t t_ns;      /* simulator time */
};

struct __attribute__((packed)) rl_welcome {
    uint32_t tick_ns;
    uint16_t beams;         /* lidar beams per scan */
    uint16_t max_range_cm;
    uint16_t car_length_cm;
    uint16_t car_width_cm;
    uint8_t  lanes;
    uint8_t  shoulder_lane; /* index of the hard shoulder, RL_NO_SHOULDER if none */
};
/* WELCOME is followed by `lanes` x int16: each lane's sideways position in cm, then
 * `lanes` x int8: each lane's direction of travel (1 = towards +x, -1 = towards -x). Lanes
 * are numbered across the road, the same for every car (from road markings and the map). */
#define RL_NO_SHOULDER 0xFFu
#define RL_MAX_LANES   8

/* Followed by `beams` x uint16 range in cm (0 = no return). Beam 0 points straight
 * ahead, beams go counter-clockwise over 360 degrees; ranges are from the car's
 * centre. beams == 0 on ticks without a new lidar scan. */
#define RL_SENSE_CRASHED   0x01u
#define RL_SENSE_WESTBOUND 0x02u   /* car drives towards -x (its compass heading) */
#define RL_SENSE_JOLT      0x04u   /* a wheel dropped into a hole this update (suspension) */
struct __attribute__((packed)) rl_sense {
    float    speed;         /* wheel speed, m/s */
    float    accel;         /* measured acceleration, m/s^2 */
    uint8_t  lane;
    uint8_t  flags;
    uint16_t beams;
    uint16_t max_range_cm;
};

#define RL_CONTROL_HAZARD_LIGHTS 0x01u
#define RL_CONTROL_SWERVE        0x02u
#define RL_CONTROL_CAUTION       0x04u
#define RL_CONTROL_NO_OVERTAKE   0x08u
#define RL_CONTROL_POTHOLE       0x10u
#define RL_CONTROL_ADVISOR       0x20u
#define RL_CONTROL_REQUEST       0x40u
struct __attribute__((packed)) rl_control {
    float    accel_cmd;     /* m/s^2, negative = brake */
    int8_t   target_lane;
    uint8_t  flags;
    uint16_t reserved;
    uint32_t sense_seq;     /* seq of the SENSE this answers */
};

/* Followed by `len` payload bytes. The simulator never reads the payload and RX
 * does not reveal the sender. */
#define RL_RADIO_MAX_PAYLOAD 1024
struct __attribute__((packed)) rl_radio {
    int16_t  rssi_dbm;      /* RX only */
    uint16_t len;
};

_Static_assert(sizeof(struct rl_hdr) == 24, "header layout");
_Static_assert(sizeof(struct rl_welcome) == 14, "welcome layout");
_Static_assert(sizeof(struct rl_sense) == 14, "sense layout");
_Static_assert(sizeof(struct rl_control) == 12, "control layout");
_Static_assert(sizeof(struct rl_radio) == 4, "radio layout");

#endif
