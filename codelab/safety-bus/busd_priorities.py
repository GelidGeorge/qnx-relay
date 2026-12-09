#!/usr/bin/env python3
"""Codelab step 6: at which priorities did busd run? Reads a decoded QNX kernel trace
(traceprinter output) and counts busd's THRUNNING events by priority.

Usage: python3 busd_priorities.py trace.txt [PROCESS_NAME]
"""
import collections
import re
import sys

path = sys.argv[1]
name = sys.argv[2] if len(sys.argv) > 2 else "busd"
lines = open(path, errors="replace").read().splitlines()

pids = set()                                  # processes with that name (from the trace header)
for i, line in enumerate(lines):
    if "PROCCREATE_NAME" in line:
        kv = dict(m.groups() for m in (re.match(r"\s+(\w+):(.*)", ln) for ln in lines[i + 1:i + 6]) if m)
        if kv.get("name", "").strip().split("/")[-1] == name:
            pids.add(kv.get("pid", "").strip())

running = collections.Counter()
for line in lines:
    m = re.match(r"^t:0x[0-9a-f]+ CPU:\d+ THREAD\s+:THRUNNING\s+pid:(\d+) tid:\d+ priority:(\d+)", line)
    if m and m.group(1) in pids:
        running[int(m.group(2))] += 1

if not pids:
    sys.exit(f"no process called {name} in {path}")
print(f"{name} (pid {', '.join(sorted(pids))}) started running:")
for prio, n in sorted(running.items()):
    print(f"  at priority {prio:3d}: {n} times")
