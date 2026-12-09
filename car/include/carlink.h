/* The car's hardware as QNX devices, provided by carlink (car/src/carlink.c).
 *
 *   /dev/vehicle/sense    read: blocks until the next 100 Hz vehicle update, returns
 *                         struct car_sense. Returns 0 bytes (end of file) when the run ends.
 *   /dev/vehicle/lidar    read: blocks until a lidar scan newer than the last one this
 *                         open file saw, returns struct car_lidar (header + ranges).
 *   /dev/vehicle/control  write: struct car_control (brake/throttle, lane, hazard lights).
 *   /dev/radio            write: raw radio payload to broadcast.
 *                         read: blocks until the next received frame, returns
 *                         struct car_radio_frame (header + payload). Every open file
 *                         sees every frame (up to CAR_RADIO_RING behind).
 *
 * In this project the "hardware" is the world simulator on the host, reached over UDP;
 * on a real car carlink would be replaced by real sensor, actuator and radio drivers
 * and nothing above it would change.
 */
#ifndef CARLINK_H
#define CARLINK_H
#include <math.h>
#include <stdint.h>
#include <time.h>

#define CAR_DEV_SENSE   "/dev/vehicle/sense"
#define CAR_DEV_LIDAR   "/dev/vehicle/lidar"
#define CAR_DEV_CONTROL "/dev/vehicle/control"
#define CAR_DEV_RADIO   "/dev/radio"

#define CAR_MAX_BEAMS   720
#define CAR_RADIO_MAX   1024
#define CAR_RADIO_RING  256
#define CAR_MAX_LANES   8
#define CAR_NO_SHOULDER 0xFFu

struct car_sense {
    uint32_t seq;             /* vehicle update number (100 Hz) */
    uint32_t scan_seq;        /* number of the latest lidar scan; changes at the lidar rate */
    uint64_t t_ns;            /* simulator time */
    uint64_t rx_mono_ns;      /* CLOCK_MONOTONIC when carlink received this update */
    float    speed;           /* m/s, wheel speed */
    float    accel;           /* m/s^2, measured */
    uint8_t  lane;            /* lane number across the road (the same for every car) */
    uint8_t  crashed;
    uint8_t  broken_down;     /* 1 = this car has broken down and stands in its lane (it can still talk) */
    uint8_t  lanes;           /* lanes on this road section */
    uint8_t  westbound;       /* compass: 1 = driving towards -x, so left and right swap */
    uint16_t car_length_cm, car_width_cm;
    uint16_t lidar_max_cm;
    uint8_t  shoulder_lane;   /* lane number of the hard shoulder, CAR_NO_SHOULDER if none */
    uint8_t  jolt;            /* 1 = a wheel dropped into a hole this update (suspension sensor) */
    int16_t  lane_y_cm[CAR_MAX_LANES];   /* each lane's sideways position on the road */
    int8_t   lane_dir[CAR_MAX_LANES];    /* each lane's direction: 1 towards +x, -1 towards -x */
};
/* Does traffic in lane `i` go the same way as this car? */
static inline int car_lane_same_way(const struct car_sense *s, int i) {
    return s->lane_dir[i] == (s->westbound ? -1 : 1);
}
/* Sideways offset (m, positive = to this car's left) from this car's lane to lane `to`. */
static inline float car_lane_offset(const struct car_sense *s, int to) {
    float d = (s->lane_y_cm[to] - s->lane_y_cm[s->lane]) / 100.0f;
    return s->westbound ? -d : d;
}

struct car_lidar {
    uint32_t scan_seq;
    uint32_t reserved;
    uint64_t t_ns;
    uint16_t beams;           /* beam 0 straight ahead, counter-clockwise over 360 degrees */
    uint16_t max_range_cm;
    uint16_t range_cm[CAR_MAX_BEAMS];   /* from the car's centre, 0 = no return */
};

#define CAR_HAZARD_LIGHTS 0x01u
#define CAR_SWERVE        0x02u     /* emergency steer: the car changes lane quickly */
#define CAR_CAUTION       0x04u     /* shown to the driver: slowed for a hazard reported nearby */
#define CAR_NO_OVERTAKE   0x08u     /* shown to the driver: don't overtake, other lane blocked */
#define CAR_POTHOLE       0x10u     /* shown to the driver: slowing for a pothole reported ahead */
#define CAR_ADVISOR       0x20u     /* shown to the driver: held to the risk advisor's speed */
#define CAR_REQUEST       0x40u     /* shown to the driver: keeping a gap, following or stopping
                                       as the car ahead asked (and this car accepted) */
struct car_control {
    float    accel_cmd;       /* m/s^2, negative = brake */
    int8_t   target_lane;
    uint8_t  flags;
    uint16_t reserved;
    uint32_t sense_seq;       /* the car_sense.seq this decision was made from */
};

struct car_radio_frame {
    uint32_t index;           /* receive counter; gaps mean this reader fell behind */
    int16_t  rssi_dbm;
    uint16_t len;
    uint64_t t_ns;            /* simulator time of reception */
    uint64_t rx_mono_ns;      /* CLOCK_MONOTONIC when carlink received it */
    uint8_t  payload[CAR_RADIO_MAX];
};
#define CAR_RADIO_HDR_LEN ((unsigned)__builtin_offsetof(struct car_radio_frame, payload))

static inline uint64_t car_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

/* Bumper-to-bumper gap (m) to the nearest return straight ahead (centre = 0) or straight
 * behind (centre = beams / 2): beams within +/-2 of centre, at most 1.2 m to the side.
 * NAN when nothing is seen (out of range, or lost in fog). Used by relayd and the driver. */
static inline float car_lidar_gap(const struct car_lidar *l, int centre, float car_len) {
    int n = l->beams;
    float best = INFINITY;
    for (int dk = -2; dk <= 2; dk++) {
        int k = (centre + dk + n) % n;
        float r = l->range_cm[k] / 100.0f;
        if (r <= 0) continue;
        float th = 2.0f * (float)M_PI * k / n;
        if (fabsf(r * sinf(th)) < 1.2f) {
            float along = fabsf(r * cosf(th));
            if (along < best) best = along;
        }
    }
    return isinf(best) ? NAN : best - car_len / 2;
}

#endif
