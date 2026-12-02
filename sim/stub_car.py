#!/usr/bin/env python3
"""Mac-side stand-in for QNX cars, for testing the world simulator quickly.

NOT the product: the real car software runs on QNX (car/). This mirrors the
baseline driver so scenarios can be tuned without booting virtual machines.

Driver models (--driver):
  human  sees the car or obstacle ahead only within fog range (same as lidar),
         reacts after 1.2 s, then brakes
  aeb    automatic emergency braking from lidar, reacts after 0.25 s
--relay-lite  on hazard, broadcast a warning by radio; any car hearing it brakes
              hard after 0.05 s and passes the warning on (a crude stand-in for Relay)

Usage: stub_car.py CAR_IDS [--driver human|aeb] [--relay-lite] [--sim 127.0.0.1]
  CAR_IDS like 1-8 or 1,3,5
"""
import argparse, math, os, select, socket, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import wire  # noqa: E402

REACTION = {"human": 1.2, "aeb": 0.25}
AUTO_REACTION = 0.05
CRUISE_GAIN = 0.5
MAX_BRAKE = 7.0


class Car:
    def __init__(self, cid, driver, relay, sim):
        self.id, self.driver, self.relay = cid, driver, relay
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.connect((sim, wire.PORT))
        self.v0 = None
        self.car_l = 4.5
        self.gap = self.prev_gap = None
        self.prev_t = None
        self.closing = 0.0
        self.tracking = False
        self.hazard_since = None       # sim time hazard first perceived
        self.warned_at = None          # sim time radio warning heard
        self.braking = False
        self.last_tx = -1.0
        self.cmd = 0.0

    def send(self, mtype, seq, t, body=b""):
        self.sock.send(wire.pack(mtype, self.id, seq, t, body))

    def on_scan(self, t, ranges, n):
        step = 2 * math.pi / n
        best = None
        for k in list(range(0, 3)) + list(range(n - 2, n)):
            r = ranges[k] / 100.0
            if r <= 0:
                continue
            th = k * step
            if abs(r * math.sin(th)) < 1.2:
                fwd = r * math.cos(th)
                best = fwd if best is None else min(best, fwd)
        g = (best - self.car_l / 2) if best is not None else None
        if g is None:
            # missed return (fog): keep the track for 0.3 s (same as car/include/driving.h)
            if self.prev_t is None or t - self.prev_t > 0.3:
                self.gap = self.prev_gap = None
                self.closing, self.tracking = 0.0, False
            return
        if self.gap is not None and self.prev_t is not None:
            c = (self.gap - g) / max(1e-3, t - self.prev_t)
            self.closing = 0.6 * self.closing + 0.4 * c if self.tracking else c
            self.tracking = True
        self.prev_gap, self.gap, self.prev_t = self.gap, g, t

    def decide(self, t, v, crashed):
        if crashed:
            return 0.0
        if self.v0 is None:
            self.v0 = v
        hazard = False
        if self.gap is not None:
            ttc = self.gap / self.closing if self.closing > 0.5 else math.inf
            hazard = ttc < 2.5 or self.gap < 0.3 * v
        if hazard and self.hazard_since is None:
            self.hazard_since = t
        if not hazard and not self.braking:
            self.hazard_since = None
        react = self.hazard_since is not None and t - self.hazard_since >= REACTION[self.driver]
        heard = self.warned_at is not None and t - self.warned_at >= AUTO_REACTION
        if react or heard:
            self.braking = True
        if self.braking:
            if v < 0.05:
                return -1.0                                  # hold stopped
            return -MAX_BRAKE
        return max(-1.0, min(1.0, CRUISE_GAIN * (self.v0 - v)))

    def maybe_warn(self, t, crashed):
        # warn as soon as this car's own lidar sees the hazard, not when the driver reacts
        if self.relay and (self.hazard_since is not None or self.braking or crashed) and t - self.last_tx >= 0.1:
            self.send(wire.RADIO_TX, 0, int(t * 1e9), wire.radio_body(b"WARN"))
            self.last_tx = t


def parse_ids(s):
    out = []
    for part in s.split(","):
        a, _, b = part.partition("-")
        out += list(range(int(a), int(b or a) + 1))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("ids")
    ap.add_argument("--driver", choices=REACTION, default="human")
    ap.add_argument("--relay-lite", action="store_true")
    ap.add_argument("--sim", default="127.0.0.1")
    a = ap.parse_args()
    cars = [Car(i, a.driver, a.relay_lite, a.sim) for i in parse_ids(a.ids)]
    by_sock = {c.sock: c for c in cars}
    for c in cars:
        c.send(wire.HELLO, 0, 0)
    done = set()
    while len(done) < len(cars):
        r, _, _ = select.select(list(by_sock), [], [], 5)
        if not r:
            # simulator not up yet: say hello again
            for c in cars:
                if c.id not in done:
                    c.send(wire.HELLO, 0, 0)
            continue
        for sock in r:
            c = by_sock[sock]
            m = wire.unpack(sock.recv(4096))
            if not m:
                continue
            mtype, _, seq, t_ns, body = m
            t = t_ns / 1e9
            if mtype == wire.WELCOME:
                c.car_l = wire.WELCOME_B.unpack_from(body)[3] / 100
            elif mtype == wire.SENSE:
                v, _, _, flags, _, ranges = wire.parse_sense(body)
                crashed = bool(flags & wire.SENSE_CRASHED)
                if ranges:
                    c.on_scan(t, ranges, len(ranges))
                cmd = c.decide(t, v, crashed)
                c.maybe_warn(t, crashed)
                hz = wire.CONTROL_HAZARD_LIGHTS if c.braking else 0
                c.send(wire.CONTROL, seq, t_ns, wire.CONTROL_B.pack(cmd, 0, hz, 0, seq))
            elif mtype == wire.RADIO_RX:
                _, payload = wire.parse_radio(body)
                if payload == b"WARN" and c.warned_at is None:
                    c.warned_at = t
            elif mtype == wire.BYE:
                done.add(c.id)


if __name__ == "__main__":
    main()
