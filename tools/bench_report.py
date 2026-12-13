#!/usr/bin/env python3
"""Relay as a messaging platform: the numbers from fleet/bench.sh, as runs/bench.md.

Reads runs/bench-*/car1.log (one line per answer, car/src/relay_bench.c) and the run's
world.jsonl (true positions, which the cars never get), and reports per case:
  - delivery: answers received / (pings x answering cars)
  - round trip app to app, by hops; it includes the simulated radio and the virtual network
    between this laptop and each QEMU machine, so it is an upper bound for Relay itself
  - Relay's own time on QNX, one way: the sender's relay_send call, each relaying car
    (relayd's age_us), and radio in -> app on the receiving car. Each part on one car's clock.
  - position: where the answering car's Relay placed car 1 (lidar gaps, no GPS) against the truth
"""
import bisect
import glob
import json
import os
import re
import statistics as st
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
LINE = re.compile(r"pong seq=(\d+) car=(\d+) rtt_us=(\d+) hops_out=(\d+) hops_back=(\d+) age_out_us=(\d+) "
                  r"age_back_us=(\d+) where=(\d+) dist_dm=(-?\d+) cars=(\d+) sim_ms=(\d+)"
                  r"(?: deliver_there_us=(\d+) deliver_here_us=(\d+) send_there_us=(\d+))?")
ORDER = ["normal", "safety", "loss10", "loss30", "loss50", "safety30", "busy", "busysafety", "busyhi", "busysafetyhi"]
WHAT = {"normal": "NORMAL, clear radio", "safety": "SAFETY, clear radio",
        "loss10": "NORMAL, 10% of frames lost", "loss30": "NORMAL, 30% lost", "loss50": "NORMAL, 50% lost",
        "safety30": "SAFETY, 30% lost", "busy": "NORMAL, every car busy, app below the busy app (priority 10 < 20)",
        "busysafety": "SAFETY, every car busy, app below the busy app (10 < 20)",
        "busyhi": "NORMAL, every car busy, app above the busy app (30 > 20)",
        "busysafetyhi": "SAFETY, every car busy, app above the busy app (30 > 20)"}


def pct(xs, p):
    xs = sorted(xs)
    return xs[min(len(xs) - 1, int(len(xs) * p))] if xs else float("nan")


def truth(run):
    """x of every car by simulator time (ms), from world.jsonl."""
    ts, xs = [], []
    for line in open(os.path.join(run, "world.jsonl")):
        f = json.loads(line)
        if "t" not in f or "cars" not in f:
            continue
        ts.append(round(f["t"] * 1000))
        xs.append({c["id"]: c["x"] for c in f["cars"]})
    return ts, xs


def case(name):
    run = os.path.join(ROOT, "runs", f"bench-{name}")
    log = os.path.join(run, "car1.log")
    if not os.path.exists(log):
        return None
    rows = [LINE.search(l) for l in open(log)]
    rows = [[int(g) if g is not None else None for g in m.groups()] for m in rows if m]
    sent = next((int(m.group(1)) for m in (re.search(r"sent (\d+) pings", l) for l in open(log)) if m), 0)
    cars = len({r[1] for r in rows}) or 11
    ts, xs = truth(run)
    by_hops, inside, pos_err, cars_ok, placed = {}, [], [], 0, 0
    # Relay delivers at once, and places the sender as soon as its chain of lidar-gap matches reaches
    # it (built from beacons, link by link). Warm-up: from the start of the run (all cars switched on
    # together, simulator time 0) to a car's first placed answer.
    first, first_placed = {}, {}
    for r in rows:
        first.setdefault(r[1], r[10])
        if r[7] == 1 and r[8] >= 0: first_placed.setdefault(r[1], r[10])
    after = [r for r in rows if r[1] in first_placed and r[10] >= first_placed[r[1]]]
    warm = {c: first_placed[c] / 1000 for c in first_placed}
    for seq, car, rtt, ho, hb, ao, ab, where, dist, cb, sim, dthere, dhere, sthere in rows:
        by_hops.setdefault(ho, []).append(rtt / 1000)
        if dthere is not None:
            # one way, car 1 -> that car: this ping's send on car 1 is not recorded; the answer's
            # send on the other car is the same call, so it stands in for it
            inside.append((sthere + ao + dthere) / 1000)
        if where == 1 and dist >= 0:
            placed += 1
            i = max(0, bisect.bisect_left(ts, sim) - 1)
            true_m = xs[i][1] - xs[i][car]
            pos_err.append(abs(dist / 10 - true_m))
            cars_ok += cb == car - 2
    n = len(rows)
    return {"name": name, "sent": sent, "cars": cars, "answers": n,
            "delivery": 100 * n / max(1, sent * 11),
            "hops": {h: (st.median(v), pct(v, 0.99), len(v)) for h, v in sorted(by_hops.items())},
            "inside_med": st.median(inside) if inside else None, "inside_99": pct(inside, 0.99) if inside else None,
            "placed": 100 * placed / max(1, n), "pos_med": st.median(pos_err) if pos_err else None,
            "pos_99": pct(pos_err, 0.99) if pos_err else None, "cars_ok": 100 * cars_ok / max(1, placed),
            "placed_after": 100 * sum(1 for r in after if r[7] == 1 and r[8] >= 0) / max(1, len(after)),
            "warm_last": warm.get(max(first)) if first else None, "never": len(first) - len(first_placed),
            "warm_med": st.median(warm.values()) if warm else None}


def main():
    names = [n for n in ORDER if os.path.exists(os.path.join(ROOT, "runs", f"bench-{n}", "car1.log"))]
    res = [r for r in (case(n) for n in names) if r]
    if not res:
        sys.exit("no runs/bench-*/car1.log: run ./fleet/bench.sh first")
    out = ["# Relay as a messaging platform: measured", "",
           "12 QNX 8.0 virtual machines (`sim/scenarios/bench_line.json`): one lane, 30 m apart, radio range 70 m, "
           "so a message to the last car is passed on 5 times. Car 1 pings every 200 ms; the 11 other cars answer. "
           "Messages signed (`relayd -k`). Run: `./fleet/bench.sh`, report: `tools/bench_report.py`.", "",
           "**Round trip** is app to app and back, measured on car 1's clock. It includes the simulated radio "
           "(2-3 ms a frame) and the virtual network between this laptop and each QEMU machine, "
           "so it is an upper bound. **Relay on QNX, one way** is only the time inside the cars: the send call, "
           "every car that passed it on, and the receiving car's radio to its app.", "",
           "| Case | Delivered | Round trip, 1 hop / 3 hops / 6 hops (median) | Relay on QNX, one way (median / 99%) |",
           "|---|---|---|---|"]
    for r in res:
        h = r["hops"]
        rt = " / ".join(f"{h[k][0]:.1f} ms" if k in h else "-" for k in (0, 2, 5))
        ins = f"{r['inside_med']:.3f} / {r['inside_99']:.3f} ms" if r["inside_med"] is not None else "-"
        pe = f"{r['pos_med']:.1f} / {r['pos_99']:.1f} m" if r["pos_med"] is not None else "-"
        out.append(f"| {WHAT.get(r['name'], r['name'])} | {r['delivery']:.1f}% ({r['answers']} of {r['sent'] * 11}) "
                   f"| {rt} | {ins} |")
    out += ["", "**Where the sender is, without GPS.** Each answering car's Relay says where car 1 is: ahead or behind, "
            "how far, and how many cars are in between, from lidar gaps matched through beacons. A message is delivered "
            "at once; its position comes as soon as the chain of matches reaches the sender (a repeat delivery "
            "if it was not known yet). Warm-up is from the cars switching on (together, at the start of the run) "
            "to a car's first answer that places car 1; car 1 starts pinging 3 s in, so 3 s is the earliest possible. "
            "The last car needs every link of the chain. The truth is the simulator's positions.", "",
            "| Case | Warm-up, median car / last car (car 12) | Placed after warm-up | Cars in between right | Distance error (median / 99%) |",
            "|---|---|---|---|---|"]
    for r in res:
        pe = f"{r['pos_med']:.1f} / {r['pos_99']:.1f} m" if r["pos_med"] is not None else "-"
        wl = f"{r['warm_last']:.1f} s" if r["warm_last"] is not None else "never"
        wm = f"{r['warm_med']:.1f} s" if r["warm_med"] is not None else "-"
        out.append(f"| {WHAT.get(r['name'], r['name'])} | {wm} / {wl}{f" ({r['never']} cars never)" if r['never'] else ''} "
                   f"| {r['placed_after']:.0f}% | {r['cars_ok']:.0f}% | {pe} |")
    out += ["", "Open question: on the same clear radio, the SAFETY runs placed car 1 later at the start "
            "(car 2, directly behind it, after 0.8 s; car 12 after 6.8 s) than the NORMAL runs (every car from the first ping), "
            "although every car beacons from 0.1 s in both. Once placed, both stay placed (97-99%). Not explained yet.", "",
            "Round trip by hops (median / 99% / answers):", ""]
    for r in res:
        out.append(f"- {WHAT.get(r['name'], r['name'])}: " + "; ".join(
            f"{k + 1} hop{'s' if k else ''} {v[0]:.1f} / {v[1]:.1f} ms ({v[2]})" for k, v in r["hops"].items()))
    path = os.path.join(ROOT, "runs", "bench.md")
    open(path, "w").write("\n".join(out) + "\n")
    print("\n".join(out))


if __name__ == "__main__":
    main()
