#!/usr/bin/env python3
"""Fleet timing test: world-simulator side of the fleet timing test.

Waits for N cars to say HELLO, then for DURATION seconds:
  * sends a TICK to every car at RATE Hz and times each reply (simulator<->car round trip)
  * every 0.5 s starts a warning at car 1; each car passes it on, the simulator
    forwards it to the next car (car k -> car k+1), and the time until the last
    car has passed it on is the end-to-end ripple time.
Usage: fleet_timing.py N [DURATION] [RATE]
"""
import select
import socket
import statistics
import struct
import sys
import time

HELLO, TICK, STATE, WARN, BYE = 1, 2, 3, 4, 5
FMT = "<IIII"
n = int(sys.argv[1])
dur = float(sys.argv[2]) if len(sys.argv) > 2 else 10
rate = float(sys.argv[3]) if len(sys.argv) > 3 else 100

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("127.0.0.1", 5555))
addr = {}
print(f"waiting for {n} cars...", flush=True)
while len(addr) < n:
    data, a = s.recvfrom(64)
    t, car, *_ = struct.unpack(FMT, data)
    if t == HELLO:
        addr[car] = a
        print(f"  car {car} joined from {a}", flush=True)

now = time.perf_counter
sent = {}            # (car, seq) -> send time
rtt = {c: [] for c in addr}
warn_start = {}
ripple = []
hop_ms = []
last_hop_t = {}
seq = 0
wseq = 0
t_end = now() + dur
next_tick = now()
next_warn = now() + 0.25
while now() < t_end:
    t = now()
    if t >= next_tick:
        seq += 1
        for c, a in addr.items():
            sent[(c, seq)] = now()
            s.sendto(struct.pack(FMT, TICK, 0, seq, 0), a)
        next_tick += 1 / rate
    if t >= next_warn:
        wseq += 1
        warn_start[wseq] = last_hop_t[wseq] = now()
        s.sendto(struct.pack(FMT, WARN, 0, wseq, 0), addr[1])
        next_warn += 0.5
    r, _, _ = select.select([s], [], [], max(0, min(next_tick, next_warn) - now()))
    while r:
        data, a = s.recvfrom(64)
        ty, car, q, hop = struct.unpack(FMT, data)
        tr = now()
        if ty == STATE and (car, q) in sent:
            rtt[car].append((tr - sent.pop((car, q))) * 1e3)
        elif ty == WARN and q in warn_start:
            hop_ms.append((tr - last_hop_t[q]) * 1e3)
            last_hop_t[q] = tr
            if car < n:
                s.sendto(struct.pack(FMT, WARN, 0, q, hop), addr[car + 1])
            else:
                ripple.append((tr - warn_start.pop(q)) * 1e3)
        r, _, _ = select.select([s], [], [], 0)

for a in addr.values():
    s.sendto(struct.pack(FMT, BYE, 0, 0, 0), a)


def pct(v, p):
    v = sorted(v)
    return v[min(len(v) - 1, int(p / 100 * len(v)))]


print(f"\n{n} cars, {dur:.0f} s, ticks at {rate:.0f} Hz")
print("round trip simulator -> car -> simulator (ms):")
for c in sorted(rtt):
    v = rtt[c]
    lost = seq - len(v)
    print(f"  car {c}: median {statistics.median(v):.3f}  99th pct {pct(v,99):.3f}  max {max(v):.3f}  lost {lost}/{seq}")
print(f"warning ripple car 1 -> car {n} ({n} hops, {len(ripple)} warnings):")
print(f"  per hop: median {statistics.median(hop_ms):.3f}  99th pct {pct(hop_ms,99):.3f}  max {max(hop_ms):.3f} ms")
print(f"  end to end: median {statistics.median(ripple):.3f}  99th pct {pct(ripple,99):.3f}  max {max(ripple):.3f} ms")
