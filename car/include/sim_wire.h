/* Message format between the world simulator (host) and each QNX-enabled car.
 * Mirrors sim/wire.py; keep the two in step. Little-endian, one UDP datagram each:
 * header (24 bytes) + body.
 *   car -> sim : HELLO, CONTROL, RADIO_TX
 *   sim -> car : WELCOME, SENSE, RADIO_RX, BYE
 * The simulator plays the physical world only (physics, sensors, radio channel);
 * every driving decision is made on the car.
 */
#ifndef SIM_WIRE_H
#define SIM_WIRE_H
#include <stdint.h>

#define SIM_MAGIC    0x4C52u     /* bytes 'R','L' */
#define SIM_VERSION  1u
#define SIM_PORT     5555

enum sim_type { SIM_HELLO = 1, SIM_WELCOME, SIM_SENSE, SIM_CONTROL, SIM_RADIO_TX, SIM_RADIO_RX, SIM_BYE };

struct __attribute__((packed)) sim_hdr {
    uint16_t magic;
    uint8_t  version;
    uint8_t  type;
    uint16_t car;
    uint16_t len;       /* body length in bytes */
    uint32_t seq;
    uint32_t reserved;
    uint64_t t_ns;      /* simulator time */
};

struct __attribute__((packed)) sim_welcome {
    uint32_t tick_ns;
    uint16_t beams;         /* lidar beams per scan */
    uint16_t max_range_cm;
    uint16_t car_length_cm;
    uint16_t car_width_cm;
    uint8_t  lanes;
    uint8_t  shoulder_lane; /* index of the hard shoulder, SIM_NO_SHOULDER if none */
};
/* WELCOME is followed by `lanes` x int16: each lane's sideways position in cm, then
 * `lanes` x int8: each lane's direction of travel (1 = towards +x, -1 = towards -x). Lanes
 * are numbered across the road, the same for every car (from road markings and the map). */
#define SIM_NO_SHOULDER 0xFFu
#define SIM_MAX_LANES   8

/* Followed by `beams` x uint16 range in cm (0 = no return). Beam 0 points straight
 * ahead, beams go counter-clockwise over 360 degrees; ranges are from the car's
 * centre. beams == 0 on ticks without a new lidar scan. */
#define SIM_SENSE_CRASHED   0x01u
#define SIM_SENSE_WESTBOUND 0x02u   /* car drives towards -x (its compass heading) */
#define SIM_SENSE_BROKEN_DOWN 0x08u /* this car has broken down: it stands in its lane and cannot move */
#define SIM_SENSE_JOLT      0x04u   /* a wheel dropped into a hole this update (suspension) */
struct __attribute__((packed)) sim_sense {
    float    speed;         /* wheel speed, m/s */
    float    accel;         /* measured acceleration, m/s^2 */
    uint8_t  lane;
    uint8_t  flags;
    uint16_t beams;
    uint16_t max_range_cm;
};

#define SIM_CONTROL_HAZARD_LIGHTS 0x01u
#define SIM_CONTROL_SWERVE        0x02u
#define SIM_CONTROL_CAUTION       0x04u
#define SIM_CONTROL_NO_OVERTAKE   0x08u
#define SIM_CONTROL_POTHOLE       0x10u
#define SIM_CONTROL_ADVISOR       0x20u
#define SIM_CONTROL_REQUEST       0x40u
struct __attribute__((packed)) sim_control {
    float    accel_cmd;     /* m/s^2, negative = brake */
    int8_t   target_lane;
    uint8_t  flags;
    uint16_t reserved;
    uint32_t sense_seq;     /* seq of the SENSE this answers */
};

/* Followed by `len` payload bytes. The simulator never reads the payload and RX
 * does not reveal the sender. */
#define SIM_RADIO_MAX_PAYLOAD 1024
struct __attribute__((packed)) sim_radio {
    int16_t  rssi_dbm;      /* RX only */
    uint16_t len;
};

_Static_assert(sizeof(struct sim_hdr) == 24, "header layout");
_Static_assert(sizeof(struct sim_welcome) == 14, "welcome layout");
_Static_assert(sizeof(struct sim_sense) == 14, "sense layout");
_Static_assert(sizeof(struct sim_control) == 12, "control layout");
_Static_assert(sizeof(struct sim_radio) == 4, "radio layout");

#endif
