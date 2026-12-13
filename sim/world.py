#!/usr/bin/env python3
"""World simulator for the Relay fleet: road, car physics, lidar in fog, radio channel.

Runs in real time on the host. Each car (a QNX virtual machine) connects over UDP (see sim/wire.py). Every tick the simulator:
  1. applies each car's latest CONTROL (a late car keeps its previous command:
     missing a deadline has a physical cost, as in a real car),
  2. moves the cars, checks for collisions,
  3. sends each car a SENSE: wheel speed, acceleration, and (at the lidar rate) a
     360-degree lidar scan whose range shrinks in fog.
Potholes (scenario "potholes": x, lane) are invisible to the lidar; a wheel crossing one
sets the SENSE jolt flag that tick, and each car's speed over each pothole is recorded.
Radio messages a car sends (RADIO_TX) are delivered to every other car within radio
range, after a delay, with random loss. Radio is not affected by fog.

The simulator knows true positions; cars never receive them (no GPS).

Usage:
    sim/world.py sim/scenarios/fog_pileup.json [--out runs/NAME] [--seed N]
Writes world.jsonl (20 frames a second, for replay) and summary.json to the out folder.
"""
import argparse
import heapq
import json
import math
import os
import random
import select
import socket
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import wire  # noqa: E402

CAR_L, CAR_W = 4.5, 1.8          # metres
MAX_ACCEL, MAX_BRAKE = 2.5, 7.0  # m/s^2 (wet road)
BRAKE_LAG = 0.15                 # s, first-order actuator lag
WRECK_DECEL = 9.0                # m/s^2, a crashed car skids to a stop
LATERAL_SPEED = 1.5              # m/s when changing lane
SWERVE_SPEED = 3.0               # m/s sideways in an emergency steer
AXLE_FROM_END = 1.0              # m, each axle's distance from its end of the car
POTHOLE_HALF_W = 0.8             # m, a wheel track within this of the pothole's centre finds it
POTHOLE_HARD_KMH = 40            # a hit above this speed counts as hard (tyre, wheel, suspension)


class Body:
    """A rectangle on the road, axis-aligned (cars drive along +x)."""
    def __init__(self, kind, ident, x, y, length, width, v=0.0, direction=1):
        self.kind, self.id = kind, ident
        self.dir = direction                 # +1 drives towards +x (eastbound), -1 westbound
        self.x, self.y, self.l, self.w = x, y, length, width
        self.v, self.a, self.cmd = v, 0.0, 0.0
        self.lane = 0
        self.target_lane = 0
        self.crashed = False
        self.flags = 0

    def box(self):
        return (self.x - self.l / 2, self.x + self.l / 2, self.y - self.w / 2, self.y + self.w / 2)


def overlap(a, b):
    ax0, ax1, ay0, ay1 = a.box()
    bx0, bx1, by0, by1 = b.box()
    return ax0 < bx1 and bx0 < ax1 and ay0 < by1 and by0 < ay1


def ray_box(sx, sy, dx, dy, box):
    """Distance along a ray from (sx,sy) in direction (dx,dy) to an axis-aligned box, or None."""
    x0, x1, y0, y1 = box
    tmin, tmax = -math.inf, math.inf
    for s, d, lo, hi in ((sx, dx, x0, x1), (sy, dy, y0, y1)):
        if abs(d) < 1e-12:
            if s < lo or s > hi:
                return None
        else:
            t0, t1 = (lo - s) / d, (hi - s) / d
            if t0 > t1:
                t0, t1 = t1, t0
            tmin, tmax = max(tmin, t0), min(tmax, t1)
            if tmin > tmax:
                return None
    return tmin if tmin > 0 else None


class World:
    def __init__(self, sc, seed):
        self.sc = sc
        self.rng = random.Random(seed)
        self.dt = 1.0 / sc.get("tick_hz", 100)
        self.lanes = sc.get("lanes", [0.0, 3.5])          # lateral position of each lane, m
        self.shoulder = sc.get("shoulder_lane", len(self.lanes) - 1)
        # direction of travel per lane: 1 eastbound, -1 westbound (default: all eastbound)
        self.lane_dirs = sc.get("lane_dirs", [1] * len(self.lanes))
        fog = sc.get("fog", {})
        self.lidar_range = fog.get("lidar_range_m", 120.0)
        self.lidar_dropout = fog.get("dropout_at_max_range", 0.0)
        self.lidar_noise = fog.get("noise_m", 0.03)
        self.beams = sc.get("lidar_beams", 72)
        self.lidar_every = max(1, round(sc.get("tick_hz", 100) / sc.get("lidar_hz", 20)))
        radio = sc.get("radio", {})
        self.radio_range = radio.get("range_m", 300.0)
        self.radio_delay = radio.get("delay_ms", 2.0) / 1e3
        self.radio_jitter = radio.get("jitter_ms", 1.0) / 1e3
        self.radio_loss = radio.get("loss", 0.0)
        self.rssi_noise = radio.get("rssi_noise_db", 1.5)
        # jamming: from_s..to_s, this extra share of frames is lost (1.0 = nothing gets through)
        self.jam = radio.get("jam")
        # one shared radio channel: frames take airtime, and a busy channel makes the next
        # frame wait (worst case: no priority between frames on the air)
        self.bitrate = radio.get("bitrate_mbps", 6.0) * 1e6
        self.frame_overhead = radio.get("frame_overhead_us", 100) / 1e6
        self.channel_free = 0.0
        self.channel_busy_s = 0.0
        self.cars = {}
        for c in sc["cars"]:
            b = Body("car", c["id"], c["x"], self.lanes[c.get("lane", 0)], CAR_L, CAR_W, c.get("v", 0.0),
                     -1 if c.get("westbound") else 1)
            b.lane = b.target_lane = c.get("lane", 0)
            if c.get("broken_down"):                   # stands in its lane; its computer and radio still work
                b.v, b.broken_down = 0.0, True
            if c.get("crashed"):                       # already wrecked when the run starts
                b.crashed, b.v, b.pre_crashed = True, 0.0, True
            self.cars[c["id"]] = b
        self.potholes = [dict(p, y=self.lanes[p.get("lane", 0)]) for p in sc.get("potholes", [])]
        self.pothole_hits = []                     # {t, car, pothole, kmh}: front wheels, first crossing
        self.pending_obstacles = sorted(sc.get("obstacles", []), key=lambda o: o.get("appears_at", 0))
        self.obstacles = []
        self.t = 0.0
        self.tick = 0
        self.collisions = []

    def bodies(self):
        return list(self.cars.values()) + self.obstacles

    def step(self):
        dt = self.dt
        while self.pending_obstacles and self.pending_obstacles[0].get("appears_at", 0) <= self.t:
            o = self.pending_obstacles.pop(0)
            b = Body("obstacle", o.get("name", "obstacle"), o["x"],
                     self.lanes[o.get("lane", 0)], o.get("length", 10.0), o.get("width", 2.5))
            b.gone_at = o.get("gone_at")         # it moves off the road then (an animal walking off)
            self.obstacles.append(b)
        self.obstacles = [o for o in self.obstacles if getattr(o, "gone_at", None) is None or self.t < o.gone_at]
        for c in self.cars.values():
            if c.crashed:
                c.a = -WRECK_DECEL if c.v > 0 else 0.0
                v = max(0.0, c.v - WRECK_DECEL * dt)
                c.x += c.dir * (c.v + v) / 2 * dt
                c.v = v
                continue
            if getattr(c, "broken_down", False):
                c.a = c.v = 0.0
                continue
            cmd = max(-MAX_BRAKE, min(MAX_ACCEL, c.cmd))
            c.a += (cmd - c.a) * min(1.0, dt / BRAKE_LAG)
            v = c.v + c.a * dt
            if v <= 0:
                v = 0.0
                c.a = max(c.a, 0.0)
            x0 = c.x
            c.x += c.dir * (c.v + v) / 2 * dt
            c.v = v
            self.wheels(c, x0)
            ty = self.lanes[max(0, min(len(self.lanes) - 1, c.target_lane))]
            if abs(ty - c.y) > 1e-3 and c.v > 0.5:
                side = SWERVE_SPEED if c.flags & wire.CONTROL_SWERVE else LATERAL_SPEED
                c.y += math.copysign(min(side * dt, abs(ty - c.y)), ty - c.y)
            c.lane = min(range(len(self.lanes)), key=lambda i: abs(self.lanes[i] - c.y))
        self.resolve_contacts()
        self.t += dt
        self.tick += 1

    def wheels(self, c, x0):
        """Did an axle of car c cross a pothole while moving from x0 to c.x?"""
        for i, p in enumerate(self.potholes):
            if abs(c.y - p["y"]) > POTHOLE_HALF_W + c.w / 2 - 0.3:
                continue
            for k, off in enumerate((c.l / 2 - AXLE_FROM_END, -(c.l / 2 - AXLE_FROM_END))):
                a0, a1 = x0 + c.dir * off, c.x + c.dir * off
                if (a0 - p["x"]) * (a1 - p["x"]) <= 0 and a0 != a1:
                    c.jolt_tick = self.tick + 1          # reported with this tick's SENSE
                    if k == 0 and not any(h["car"] == c.id and h["pothole"] == i for h in self.pothole_hits):
                        self.pothole_hits.append({"t": round(self.t, 3), "car": c.id, "pothole": i,
                                                  "kmh": round(c.v * 3.6, 1)})

    def resolve_contacts(self):
        """Detect collisions and keep bodies from passing through each other.

        Equal-mass cars in contact share speed (fully inelastic); a fixed obstacle
        stops a car. The rear body is pushed back to touching. A few passes let a
        push travel down a line of wrecks. Only the first contact of each pair is
        recorded as a collision.
        """
        seen = {frozenset((p["a"], p["b"])) for p in self.collisions}
        for _ in range(4):
            moved = False
            bodies = sorted(self.bodies(), key=lambda b: -b.x)     # front of the road first
            for i, hi in enumerate(bodies):
                for lo in bodies[i + 1:]:
                    if (hi.kind != "car" and lo.kind != "car") or not overlap(hi, lo):
                        continue
                    head_on = hi.kind == "car" and lo.kind == "car" and hi.dir != lo.dir
                    # front/rear in the direction of travel (westbound: the smaller x is ahead)
                    going = hi.dir if hi.kind == "car" else lo.dir
                    front, rear = (lo, hi) if going < 0 and not head_on else (hi, lo)
                    key = frozenset((rear.id, front.id))
                    if key not in seen:
                        seen.add(key)
                        rel = rear.v + front.v if head_on else abs(rear.v - front.v)
                        self.collisions.append({"t": round(self.t, 3), "a": rear.id, "b": front.id,
                                                "impact_speed_kmh": round(rel * 3.6, 1)})
                    for x in (front, rear):
                        if x.kind == "car":
                            x.crashed = True
                    if head_on:                            # both stop where they are
                        front.v = rear.v = 0.0
                        continue
                    if rear.kind != "car":                 # car beside/ahead of an obstacle: just stop it
                        front.v = 0.0
                        continue
                    if front.kind != "car":
                        rear.v = 0.0
                    elif rear.v > front.v:
                        rear.v = front.v = (rear.v + front.v) / 2
                    rear.x = front.x - rear.dir * ((rear.l + front.l) / 2 + 0.01)
                    moved = True
            if not moved:
                break

    def lidar(self, car):
        """One 360-degree scan from the car's centre; ranges in cm, 0 = no return."""
        n, rmax = self.beams, self.lidar_range
        step = 2 * math.pi / n
        out = [0] * n
        best = [math.inf] * n
        for b in self.bodies():
            if b is car or abs(b.x - car.x) > rmax + b.l or abs(b.y - car.y) > rmax + b.w:
                continue      # (beams are found in road directions, then turned to the car's)
            box = b.box()
            ac = math.atan2(b.y - car.y, b.x - car.x)
            ds = [((math.atan2(py - car.y, px - car.x) - ac + math.pi) % (2 * math.pi)) - math.pi
                  for px in box[:2] for py in box[2:]]
            k0, k1 = math.ceil((ac + min(ds)) / step), math.floor((ac + max(ds)) / step)
            for k in range(k0, k1 + 1):
                th = k * step
                r = ray_box(car.x, car.y, math.cos(th), math.sin(th), box)
                if r is not None and r < best[k % n]:
                    best[k % n] = r
        for k in range(n):
            r = best[k]
            if r > rmax or self.rng.random() < self.lidar_dropout * (r / rmax):
                continue
            r += self.rng.gauss(0, self.lidar_noise)
            out[k] = max(1, min(65535, int(r * 100)))
        if car.dir < 0:                          # beam 0 is the car's own straight ahead
            out = out[n // 2:] + out[:n // 2]
        return out

    def airtime(self, nbytes, now):
        """Reserve the channel for one frame; return how long until it has been sent."""
        dur = self.frame_overhead + (nbytes + 46) * 8 / self.bitrate     # + headers on the air
        start = max(now, self.channel_free)
        self.channel_free = start + dur
        self.channel_busy_s += dur
        return self.channel_free - now

    def radio_targets(self, sender):
        for c in self.cars.values():
            if c is sender:
                continue
            d = math.hypot(c.x - sender.x, c.y - sender.y)
            loss = self.radio_loss
            if self.jam and self.jam["from_s"] <= self.t < self.jam["to_s"]:
                loss = 1 - (1 - loss) * (1 - self.jam["loss"])
            if d <= self.radio_range and self.rng.random() >= loss:
                rssi = int(round(-40 - 20 * math.log10(max(d, 1.0)) + self.rng.gauss(0, self.rssi_noise)))
                delay = self.radio_delay + self.rng.uniform(0, self.radio_jitter)
                yield c, rssi, delay

    def frame(self):
        new = self.collisions[getattr(self, "_logged", 0):]
        self._logged = len(self.collisions)
        hits = self.pothole_hits[getattr(self, "_hits_logged", 0):]
        self._hits_logged = len(self.pothole_hits)
        fr = self._frame()
        if new:
            fr["collisions"] = new
        if hits:
            fr["pothole_hits"] = hits
        return fr

    def _frame(self):
        return {"t": round(self.t, 3),
                "cars": [{"id": c.id, "x": round(c.x, 2), "y": round(c.y, 2), "v": round(c.v, 2),
                          "a": round(c.a, 2), "cmd": round(c.cmd, 2), "crashed": c.crashed,
                          "broken_down": getattr(c, "broken_down", False),
                          "hazard": bool(c.flags & wire.CONTROL_HAZARD_LIGHTS), "dir": c.dir,
                          "swerve": bool(c.flags & wire.CONTROL_SWERVE),
                          "caution": bool(c.flags & wire.CONTROL_CAUTION),
                          "no_overtake": bool(c.flags & wire.CONTROL_NO_OVERTAKE),
                          "pothole": bool(c.flags & wire.CONTROL_POTHOLE),
                          "advisor": bool(c.flags & wire.CONTROL_ADVISOR),
                          "asked": bool(c.flags & wire.CONTROL_REQUEST)}
                         for c in self.cars.values()],
                "obstacles": [{"id": o.id, "x": o.x, "y": o.y, "l": o.l, "w": o.w} for o in self.obstacles]}


def pct(v, p):
    v = sorted(v)
    return v[min(len(v) - 1, int(p / 100 * len(v)))] if v else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("scenario")
    ap.add_argument("--out")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--join-timeout", type=float, default=120)
    ap.add_argument("--jam", metavar="LOSS,FROM_S,TO_S",
                    help="jam the radio: lose this share of frames between these times")
    args = ap.parse_args()
    sc = json.load(open(args.scenario))
    if args.jam:
        loss, a, b = (float(x) for x in args.jam.split(","))
        sc.setdefault("radio", {})["jam"] = {"loss": loss, "from_s": a, "to_s": b}
    name = sc.get("name", os.path.splitext(os.path.basename(args.scenario))[0])
    out = args.out or os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "runs",
                                   f"{name}-{time.strftime('%Y%m%d-%H%M%S')}")
    os.makedirs(out, exist_ok=True)
    w = World(sc, args.seed)

    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind((sc.get("bind", "127.0.0.1"), wire.PORT))
    addr = {}
    print(f"[sim] {name}: waiting for cars {sorted(w.cars)} on UDP port {wire.PORT}", flush=True)
    deadline = time.monotonic() + args.join_timeout
    while len(addr) < len(w.cars):
        r, _, _ = select.select([s], [], [], max(0, deadline - time.monotonic()))
        if not r:
            sys.exit(f"[sim] timed out; joined: {sorted(addr)}")
        data, a = s.recvfrom(2048)
        m = wire.unpack(data)
        if m and m[0] == wire.HELLO and m[1] in w.cars and m[1] not in addr:
            addr[m[1]] = a
            print(f"[sim]   car {m[1]} joined", flush=True)
    welcome = wire.WELCOME_B.pack(int(w.dt * 1e9), w.beams, int(w.lidar_range * 100),
                                  int(CAR_L * 100), int(CAR_W * 100), len(w.lanes),
                                  wire.NO_SHOULDER if w.shoulder is None else w.shoulder) + \
        struct.pack(f"<{len(w.lanes)}h", *(round(y * 100) for y in w.lanes)) + \
        struct.pack(f"<{len(w.lanes)}b", *w.lane_dirs)
    for cid, a in addr.items():
        s.sendto(wire.pack(wire.WELCOME, cid, 0, 0, welcome), a)
    time.sleep(0.2)

    log = open(os.path.join(out, "world.jsonl"), "w")
    log.write(json.dumps({"scenario": sc, "car_length": CAR_L, "car_width": CAR_W,
                          "lanes": w.lanes, "lidar_range": w.lidar_range,
                          "radio_range": w.radio_range, "shoulder_lane": w.shoulder, "frame_hz": 20}) + "\n")
    sent_at = {}                                       # (car, seq) -> host time SENSE sent
    latency = {cid: [] for cid in w.cars}              # ms from SENSE to matching CONTROL
    late = {cid: 0 for cid in w.cars}                  # ticks applied without a fresh CONTROL
    fresh = {cid: True for cid in w.cars}
    radio_q = []                                       # (due, n, car_id, bytes)
    radio_stats = {"tx": 0, "rx": 0}
    radio_log = []
    n_q = 0
    duration = sc.get("duration_s", 20)
    frame_every = max(1, round(1 / w.dt / 20))
    t0 = time.monotonic()
    next_tick = t0

    print(f"[sim] running {duration} s at {1 / w.dt:.0f} Hz", flush=True)
    while w.t < duration:
        now = time.monotonic()
        if now >= next_tick:
            for cid in w.cars:
                if not fresh[cid]:
                    late[cid] += 1
                fresh[cid] = False
            w.step()
            seq = w.tick
            scan = (w.tick % w.lidar_every) == 0
            t_ns = int(w.t * 1e9)
            for cid, c in w.cars.items():
                ranges = w.lidar(c) if scan else []
                flags = (wire.SENSE_CRASHED if c.crashed else 0) | \
                    (wire.SENSE_BROKEN_DOWN if getattr(c, 'broken_down', False) else 0) | (wire.SENSE_WESTBOUND if c.dir < 0 else 0) | \
                    (wire.SENSE_JOLT if getattr(c, "jolt_tick", -1) == w.tick else 0)
                body = wire.sense_body(c.v, c.a, c.lane, flags,
                                       int(w.lidar_range * 100), ranges)
                sent_at[(cid, seq)] = time.monotonic()
                s.sendto(wire.pack(wire.SENSE, cid, seq, t_ns, body), addr[cid])
            sent_at = {k: v for k, v in sent_at.items() if k[1] > seq - 50}
            if w.tick % frame_every == 0:
                fr = w.frame()
                if radio_log:
                    fr["radio"] = radio_log
                    radio_log = []
                log.write(json.dumps(fr) + "\n")
            next_tick += w.dt
            if time.monotonic() - next_tick > 0.05:      # fell far behind: resync, count it
                next_tick = time.monotonic()
        while radio_q and radio_q[0][0] <= time.monotonic():
            _, _, cid, data = heapq.heappop(radio_q)
            s.sendto(data, addr[cid])
            radio_stats["rx"] += 1
        wake = min([next_tick] + ([radio_q[0][0]] if radio_q else []))
        r, _, _ = select.select([s], [], [], max(0, wake - time.monotonic()))
        while r:
            data, a = s.recvfrom(4096)
            m = wire.unpack(data)
            if m:
                mtype, cid, seq, _, body = m
                if cid in w.cars and addr.get(cid) == a:
                    c = w.cars[cid]
                    if mtype == wire.CONTROL:
                        cmd, tl, flags, _, sseq = wire.CONTROL_B.unpack_from(body)
                        c.cmd, c.target_lane, c.flags = cmd, tl, flags
                        if (cid, sseq) in sent_at:
                            latency[cid].append((time.monotonic() - sent_at.pop((cid, sseq))) * 1e3)
                        if sseq == w.tick:
                            fresh[cid] = True
                    elif mtype == wire.RADIO_TX:
                        _, payload = wire.parse_radio(body)
                        radio_stats["tx"] += 1
                        # for the replay view only: the first bytes of each transmission, as an
                        # over-the-air sniffer would see them (cars never get this): the envelope,
                        # plus the start of a hazard or manoeuvre message (signed, not encrypted)
                        entry = {"t": round(w.t, 3), "from": cid, "bytes": len(payload),
                                 "hdr": payload[:54 if payload[4:6] in (b"\x01\x00", b"\x03\x00") else 42].hex()}
                        radio_log.append(entry)
                        on_air = w.airtime(len(payload), time.monotonic())
                        to = []                                 # replay only: who got it, after how many ms
                        for tgt, rssi, delay in w.radio_targets(c):
                            delay += on_air
                            to.append([tgt.id, round(delay * 1e3, 2)])
                            n_q += 1
                            pkt = wire.pack(wire.RADIO_RX, tgt.id, n_q, int(w.t * 1e9),
                                            wire.radio_body(payload, rssi))
                            heapq.heappush(radio_q, (time.monotonic() + delay, n_q, tgt.id, pkt))
                        entry["to"] = to
            r, _, _ = select.select([s], [], [], 0)

    for cid, a in addr.items():
        s.sendto(wire.pack(wire.BYE, cid, 0, int(w.t * 1e9)), a)
    log.write(json.dumps(w.frame()) + "\n")
    log.close()

    crashed = sorted(c.id for c in w.cars.values() if c.crashed and not getattr(c, "pre_crashed", False))
    summary = {
        "scenario": name, "duration_s": duration, "wall_time_s": round(time.monotonic() - t0, 2),
        "collisions": w.collisions, "cars_crashed": crashed,
        "pothole_hits": w.pothole_hits,
        "pothole_hard_hits": sorted({h["car"] for h in w.pothole_hits if h["kmh"] > POTHOLE_HARD_KMH}),
        "radio": dict(radio_stats, channel_busy_pct=round(100 * w.channel_busy_s / max(duration, 1e-9), 1)),
        "control": {str(cid): {"median_ms": round(pct(v, 50), 3) if v else None,
                               "p99_ms": round(pct(v, 99), 3) if v else None,
                               "max_ms": round(max(v), 3) if v else None,
                               "late_ticks": late[cid], "ticks": w.tick}
                    for cid, v in latency.items()},
        "final": {str(c.id): {"x": round(c.x, 1), "v_kmh": round(c.v * 3.6, 1), "lane": c.lane, "dir": c.dir}
                  for c in w.cars.values()},
    }
    json.dump(summary, open(os.path.join(out, "summary.json"), "w"), indent=1)
    print(f"[sim] done in {summary['wall_time_s']} s wall time; out: {os.path.relpath(out)}")
    print(f"[sim] cars crashed: {len(crashed)} of {len(w.cars)} {crashed}")
    for col in w.collisions:
        print(f"[sim]   t={col['t']:6.2f}s  {col['a']} hit {col['b']} at {col['impact_speed_kmh']} km/h")
    if w.potholes:
        print(f"[sim] pothole hits over {POTHOLE_HARD_KMH} km/h: {len(summary['pothole_hard_hits'])} cars "
              f"{summary['pothole_hard_hits']}; speeds: " +
              ", ".join(f"car {h['car']} {h['kmh']:.0f}" for h in w.pothole_hits))
    worst = max((v["p99_ms"] or 0) for v in summary["control"].values())
    print(f"[sim] control replies: worst 99th percentile {worst:.2f} ms, "
          f"late ticks {sum(late.values())} of {w.tick * len(w.cars)}; radio tx {radio_stats['tx']} rx {radio_stats['rx']}")


if __name__ == "__main__":
    main()
