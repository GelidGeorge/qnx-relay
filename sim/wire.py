"""Message format between the world simulator (on the host) and each QNX-enabled car.

The same layout is defined for C in car/include/sim_wire.h; keep the two in step.
All fields are little-endian. Every message is one UDP datagram:

    header (24 bytes) + body

Header: magic 'RL' (0x4C52), version, type, car id, body length, sequence number,
reserved, simulator time in nanoseconds.

Directions:
    car -> sim : HELLO, CONTROL, RADIO_TX
    sim -> car : WELCOME, SENSE, RADIO_RX, BYE

The simulator plays the physical world only: physics, sensors and the radio channel.
All driving decisions are made on the cars.
"""
import struct

MAGIC = 0x4C52          # bytes 'R','L'
VERSION = 1
PORT = 5555

HELLO, WELCOME, SENSE, CONTROL, RADIO_TX, RADIO_RX, BYE = 1, 2, 3, 4, 5, 6, 7

HDR = struct.Struct("<HBBHHIIQ")       # magic ver type car len seq reserved t_ns  (24 bytes)

# WELCOME body: tick period ns, lidar beam count, lidar max range cm, car length cm,
#               car width cm, lane count, hard-shoulder lane index (0xFF = none)
#               -- followed by lane count x int16: each lane's sideways position in cm.
#               Lanes are numbered across the road, the same for every car (as read
#               from the road's markings and map).
WELCOME_B = struct.Struct("<IHHHHBB")
NO_SHOULDER = 0xFF

# SENSE body: wheel speed m/s, measured acceleration m/s^2, lane index, flags,
#             beam count, max range cm  -- followed by beam_count x uint16 range in cm
#             (0 = no return). Beam 0 points straight ahead; beams go counter-clockwise
#             (to the left) evenly over 360 degrees. Ranges are from the car's centre.
#             beam_count is 0 on ticks without a new lidar scan.
SENSE_B = struct.Struct("<ffBBHH")
SENSE_CRASHED = 0x01                    # flag: this car has collided and is stopped
SENSE_WESTBOUND = 0x02                  # flag: this car drives towards -x (compass heading)
SENSE_BROKEN_DOWN = 0x08               # flag: this car has broken down and stands in its lane
SENSE_JOLT = 0x04                       # flag: a wheel dropped into a hole this tick (suspension
                                        # sensor: lidar can't see a pothole, a wheel feels it)

# CONTROL body: commanded acceleration m/s^2 (negative = brake), target lane,
#               flags, reserved, seq of the SENSE this answers
CONTROL_B = struct.Struct("<fbBHI")
CONTROL_HAZARD_LIGHTS = 0x01
CONTROL_SWERVE = 0x02                   # emergency steer: change lane quickly
# for the replay view only (what the car is doing and telling its driver):
CONTROL_CAUTION = 0x04                  # slowed down for a hazard reported nearby
CONTROL_NO_OVERTAKE = 0x08              # "don't overtake": the other lane is blocked ahead
CONTROL_POTHOLE = 0x10                  # slowing down for a pothole reported ahead
CONTROL_ADVISOR = 0x20                  # held to the risk advisor's speed
CONTROL_REQUEST = 0x40                  # keeping a gap / following / stopping as the car ahead asked

# RADIO_TX / RADIO_RX body: signal strength dBm (RX only; 0 on TX), payload length,
#                           then payload bytes. The simulator never looks inside the
#                           payload, and RX does not reveal who sent it.
RADIO_B = struct.Struct("<hH")
RADIO_MAX_PAYLOAD = 1024


def pack(mtype, car, seq, t_ns, body=b""):
    return HDR.pack(MAGIC, VERSION, mtype, car, len(body), seq, 0, t_ns) + body


def unpack(data):
    """Return (type, car, seq, t_ns, body) or None if malformed."""
    if len(data) < HDR.size:
        return None
    magic, ver, mtype, car, blen, seq, _, t_ns = HDR.unpack_from(data)
    if magic != MAGIC or ver != VERSION or len(data) < HDR.size + blen:
        return None
    return mtype, car, seq, t_ns, data[HDR.size:HDR.size + blen]


def sense_body(speed, accel, lane, flags, max_range_cm, ranges_cm):
    return SENSE_B.pack(speed, accel, lane, flags, len(ranges_cm), max_range_cm) + \
        struct.pack(f"<{len(ranges_cm)}H", *ranges_cm)


def parse_sense(body):
    speed, accel, lane, flags, n, max_cm = SENSE_B.unpack_from(body)
    ranges = struct.unpack_from(f"<{n}H", body, SENSE_B.size) if n else ()
    return speed, accel, lane, flags, max_cm, ranges


def radio_body(payload, rssi=0):
    return RADIO_B.pack(rssi, len(payload)) + payload


def parse_radio(body):
    rssi, n = RADIO_B.unpack_from(body)
    return rssi, body[RADIO_B.size:RADIO_B.size + n]
