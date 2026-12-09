#!/usr/bin/env python3
"""Summarise one fleet run (runs/LABEL) as a TSV row, or turn rows into a Markdown table.
  run_summary.py runs/LABEL NAME      -> one TSV line
  run_summary.py --table results.tsv  -> Markdown table (median over seeds)
"""
import glob
import json
import os
import re
import statistics
import sys


def row(folder, name):
    s = json.load(open(os.path.join(folder, "summary.json")))
    frames = [json.loads(line) for line in open(os.path.join(folder, "world.jsonl"))][1:]
    hard, stopped = set(), set()
    for f in frames:
        for c in f["cars"]:
            if c["cmd"] < -3 and not c["crashed"]:
                hard.add(c["id"])
            if c["v"] < 1.0 and not c["crashed"]:
                stopped.add(c["id"])
    logs = "".join(open(p).read() for p in glob.glob(os.path.join(folder, "car*.log")))

    def num(pat):
        return [int(x) for x in re.findall(pat, logs)]

    send = num(r"safety send worst (\d+) us")
    late = sum(v["late_ticks"] for v in s["control"].values())
    ticks = sum(v["ticks"] for v in s["control"].values())
    restarts = len(re.findall(r"relay_guard: relayd died", logs))
    shoulder = len(re.findall(r"steered onto the hard shoulder", logs))
    caught = len(re.findall(r"SENSE CHECK", logs))
    return [name, os.path.basename(folder), str(len(s["cars_crashed"])), str(len(hard)),
            str(max(send) if send else ""), f"{100 * late / max(ticks, 1):.1f}",
            str(sum(num(r"bad signatures dropped (\d+)")) + sum(num(r"changed on the way dropped (\d+)")) + sum(num(r"replays dropped (\d+)"))), str(restarts),
            str(shoulder), str(len(stopped)), str(caught),
            str(len(s["pothole_hard_hits"])) if s.get("pothole_hits") else "-"]


def table(path):
    rows = [line.rstrip("\n").split("\t") for line in open(path) if line.strip()]
    order, by = [], {}
    for r in rows:
        if r[0] not in by:
            order.append(r[0])
            by[r[0]] = []
        by[r[0]].append(r)
    out = ["| Experiment | Runs | Cars crashed, each run (8 cars unless the scenario says otherwise) | Cars braking hard | "
           "Safety send worst (µs, app → radio) | Control deadlines missed | Forged, tampered or replayed messages dropped | relayd restarts | Took the shoulder | Cars that stopped | Cars that caught a lie | Cars hitting a pothole over 40 km/h |",
           "|---|---|---|---|---|---|---|---|---|---|---|---|"]
    for n in order:
        rs = by[n]

        def med(i, rs=rs):
            return statistics.median(float(r[i]) for r in rs if r[i] != "")

        safe = [r[4] for r in rs if r[4]]
        out.append(f"| {n} | {len(rs)} | {', '.join(r[2] for r in rs)} | {', '.join(r[3] for r in rs)} | "
                   f"{max(int(x) for x in safe) if safe else '-'} | {med(5):.1f}% | "
                   f"{sum(int(r[6]) for r in rs)} | {sum(int(r[7]) for r in rs)} | "
                   f"{', '.join(r[8] if len(r) > 8 else '0' for r in rs)} | "
                   f"{', '.join(r[9] if len(r) > 9 else '-' for r in rs)} | {', '.join(r[10] if len(r) > 10 else '-' for r in rs)} | "
                   f"{', '.join(r[11] if len(r) > 11 else '-' for r in rs)} |")
    return "\n".join(out)


if __name__ == "__main__":
    if sys.argv[1] == "--table":
        print(table(sys.argv[2]))
    else:
        print("\t".join(row(sys.argv[1], sys.argv[2])))
