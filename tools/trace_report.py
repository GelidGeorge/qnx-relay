#!/usr/bin/env python3
"""Read a decoded QNX kernel trace (traceprinter output) of one car and report what
decides whether a safety message is on time:

  - the priority relayd's request thread runs at when it serves apps (with priority
    inheritance it borrows the calling app's priority; without (experiment B), it stays at 10)
  - how long that thread sat READY (wanting the CPU) and who had the CPU meanwhile
  - how long the driver (the 100 Hz control loop) was blocked in one go

Usage: tools/trace_report.py runs/NAME/car1.trace.txt [--json]
Standard-library Python only.
"""
import collections
import json
import re
import sys

EV = re.compile(r"^t:0x([0-9a-f]+) CPU:\d+ THREAD\s+:(TH\w+)\s+pid:(\d+) tid:(\d+)(?: priority:(\d+))?")
NAME_HDR = re.compile(r"^t:0x[0-9a-f]+ CPU:\d+ PROCESS\s+:(PROCCREATE_NAME|PROCTHREAD_NAME)")
KV = re.compile(r"^\s+(\w+):(.*)$")


def parse(path):
    hz = 24e6
    procs, threads = {}, {}
    events = []
    pending = None
    with open(path, errors="replace") as f:
        for line in f:
            if "TRACE_CYCLES_PER_SEC::" in line:
                hz = float(line.split("::")[1])
                continue
            m = NAME_HDR.match(line)
            if m:
                pending = {"kind": m.group(1)}
                continue
            if pending is not None:
                kv = KV.match(line)
                if kv:
                    pending[kv.group(1)] = kv.group(2).strip()
                    if "name" in pending:
                        if pending["kind"] == "PROCCREATE_NAME":
                            procs[int(pending["pid"])] = pending["name"].split("/")[-1]
                        else:
                            threads[(int(pending["pid"]), int(pending["tid"]))] = pending["name"]
                        pending = None
                    continue
                pending = None
            m = EV.match(line)
            if m:
                events.append((int(m.group(1), 16), m.group(2), int(m.group(3)), int(m.group(4)),
                               int(m.group(5)) if m.group(5) else None))
    events.sort(key=lambda e: e[0])
    return hz, procs, threads, events


def label(procs, threads, pid, tid):
    p = procs.get(pid, str(pid))
    t = threads.get((pid, tid))
    return f"{p}/{t}" if t else f"{p}/tid{tid}"


def main():
    path = sys.argv[1]
    hz, procs, threads, ev = parse(path)
    pid_of = {name: pid for pid, name in procs.items()}
    relayd, driver = pid_of.get("relayd"), pid_of.get("driver")
    if relayd is None or driver is None:
        sys.exit("trace has no relayd or driver process")
    serve = (relayd, 1)                     # relayd's main thread serves /dev/relay requests
    drv = (driver, 1)

    running = None
    run_prio = collections.Counter()        # priority relayd's request thread ran at -> count
    ready_since, ready_waits = None, []     # (duration_ms, who had the CPU at the end)
    ready_spans = []                        # (start, end) cycles relayd's request thread sat READY
    cpu_by = collections.Counter()
    last_t = ev[0][0]
    drv_block_since, drv_blocks = None, []
    for t, state, pid, tid, prio in ev:
        if running is not None:
            cpu_by[running] += t - last_t
        last_t = t
        key = (pid, tid)
        if state == "THRUNNING":
            if ready_since is not None and key == serve:
                ready_waits.append(((t - ready_since[0]) / hz * 1e3, ready_since[1]))
                ready_spans.append((ready_since[0], t))
                ready_since = None
            running = key
            if key == serve and prio is not None:
                run_prio[prio] += 1
        elif state == "THREADY" and key == serve:
            ready_since = (t, running)
        if key == drv:
            if state in ("THREPLY", "THSEND"):
                drv_block_since = t
            elif state in ("THRUNNING", "THREADY") and drv_block_since is not None:
                drv_blocks.append(((t - drv_block_since) / hz * 1e3, drv_block_since, t))
                drv_block_since = None

    # Why was the driver blocked? If relayd's request thread sat READY (wanting the CPU,
    # not getting it) for most of the block, QNX scheduling held it up (an inversion).
    # Otherwise the driver was simply waiting for the next sensor update to arrive.
    long_blocks = [b for b in drv_blocks if b[0] > 20]
    by_relayd = 0
    for d, b0, b1 in long_blocks:
        held = sum(max(0, min(b1, r1) - max(b0, r0)) for r0, r1 in ready_spans)
        if held > 0.5 * (b1 - b0):
            by_relayd += 1
    drv_blocks = [b[0] for b in drv_blocks]
    total = sum(cpu_by.values()) or 1
    worst_wait = max(ready_waits, default=(0.0, None))
    if ready_spans:                         # who actually had the CPU during the worst wait
        w0, w1 = max(ready_spans, key=lambda r: r[1] - r[0])
        use, run, lt = collections.Counter(), None, None
        for t, state, pid, tid, prio in ev:
            if t > w1:
                break
            if run is not None and lt is not None and t > w0:
                use[run] += t - max(lt, w0)
            lt = t
            if state == "THRUNNING":
                run = (pid, tid)
        if use:
            worst_wait = (worst_wait[0], use.most_common(1)[0][0])
    out = {
        "trace": path,
        "seconds": round((ev[-1][0] - ev[0][0]) / hz, 2),
        "relayd_request_thread_priorities": dict(sorted(run_prio.items())),
        "relayd_ready_wait_worst_ms": round(worst_wait[0], 3),
        "relayd_ready_wait_worst_cpu_holder": label(procs, threads, *worst_wait[1]) if worst_wait[1] else None,
        "relayd_ready_waits_over_5ms": sum(1 for w, _ in ready_waits if w > 5),
        "driver_longest_block_ms": round(max(drv_blocks, default=0), 3),
        "driver_blocks_over_20ms": sum(1 for b in drv_blocks if b > 20),
        "driver_blocks_over_20ms_held_by_relayd_waiting_for_cpu": by_relayd,
        "driver_blocks_over_20ms_waiting_for_sensor_data": len(long_blocks) - by_relayd,
        "cpu_share_pct": {label(procs, threads, *k): round(100 * v / total, 1)
                          for k, v in cpu_by.most_common(6)},
    }
    if "--json" in sys.argv:
        print(json.dumps(out, indent=1))
        return
    print(f"kernel trace {path}: {out['seconds']} s on one CPU")
    pr = ", ".join(f"priority {p}: {n}x" for p, n in out["relayd_request_thread_priorities"].items())
    print(f"  relayd's request thread ran at: {pr}")
    print(f"  longest wait for the CPU by that thread: {out['relayd_ready_wait_worst_ms']} ms "
          f"(CPU held by {out['relayd_ready_wait_worst_cpu_holder']}); waits over 5 ms: {out['relayd_ready_waits_over_5ms']}")
    print(f"  driver (100 Hz control loop) longest single block: {out['driver_longest_block_ms']} ms; "
          f"blocks over 20 ms: {out['driver_blocks_over_20ms']} "
          f"(held up inside QNX by relayd waiting for the CPU: {out['driver_blocks_over_20ms_held_by_relayd_waiting_for_cpu']}; "
          f"waiting for sensor data from outside: {out['driver_blocks_over_20ms_waiting_for_sensor_data']})")
    print("  CPU share: " + ", ".join(f"{k} {v}%" for k, v in out["cpu_share_pct"].items()))


if __name__ == "__main__":
    main()
