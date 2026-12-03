# Results

All numbers come from QNX 8.0 cars (QEMU aarch64 virtual machines under Apple's Hypervisor,
1 CPU each) running this repository's code, 8 cars at once on one Mac. Every experiment ran
3 times with different simulator seeds (fog dropouts, radio loss, noise). Reproduce
everything with `fleet/experiments.sh` (about 40 minutes); this table is its output
(`runs/results.md`).

## Scenarios

- **Fog pile-up** (`sim/scenarios/fog_pileup.json`): one lane plus a hard shoulder, dense
  fog (lidar sees 35 m), 8 cars at 80 km/h with uneven gaps of 15.5–21 m, a stalled truck
  in the lane. Radio reaches 300 m.
- **Multi-hop** (`fog_pileup_multihop.json`): the same, but the radio reaches only 50 m
  (about two cars), so warnings must be relayed car to car.
- **Busy car**: fog pile-up, with Maker A's app on every car keeping the CPU busy 400 ms of
  every 500 ms at priority 20 and sending 50 map tiles (900 bytes) a second.
  - **A**: Relay as designed.
  - **B**: priority inheritance off on `/dev/relay`'s channel (`relayd -I`, one flag:
    `_NTO_CHF_FIXED_PRIORITY`).
  - **C**: no urgency levels: safety messages wait in the same queue as bulk data (`relayd -n`).
- **Restart**: relayd on car 3 is killed (SIGKILL) at 3.5 s, just before the danger.
- **Security, forgery**: clear road, no hazard; car 8 is hacked and forges "stopped object
  ahead" warnings in the lead car's name for 2 seconds. Without and with signing (`relayd -k`).
- **Security, replay**: car 8 records a genuine signed hazard warning during a fog run, then
  re-broadcasts it 8 s into a clear-road run, rewriting only the unsigned relay fields so it
  looks like the lead car passing it on. Without and with signing. (The simulator's clock
  restarts each run, so the replay is set 8 s in, well past the recording's send time.)

Drivers are humans (1.2 s reaction) in every run; "Relay" runs add ChainBreak.

## Table

| Experiment | Runs | Cars crashed (of 8), each run | Cars braking hard | Safety send worst (µs, app → radio) | Control deadlines missed | Forged or replayed messages dropped | relayd restarts |
|---|---|---|---|---|---|---|---|
| no-relay | 3 | 8, 8, 8 | 1, 1, 0 | - | 0.0% | 0 | 0 |
| relay | 3 | 1, 1, 1 | 8, 8, 8 | 264 | 0.0% | 0 | 0 |
| no-relay-multihop | 3 | 8, 8, 8 | 1, 1, 0 | - | 0.0% | 0 | 0 |
| relay-multihop | 3 | 1, 1, 1 | 8, 8, 8 | 1788 | 0.0% | 0 | 0 |
| A-qnx-as-designed | 3 | 1, 1, 1 | 8, 8, 8 | 254 | 0.7% | 0 | 0 |
| B-no-inheritance | 3 | 2, 2, 2 | 7, 6, 7 | 155 | 77.9% | 0 | 0 |
| C-one-queue | 3 | 5, 4, 5 | 8, 8, 8 | 3994042 | 1.1% | 66 | 0 |
| restart | 3 | 1, 1, 1 | 8, 8, 8 | 129 | 0.0% | 0 | 3 |
| attack-unsigned | 3 | 0, 0, 0 | 6, 5, 5 | 68 | 0.0% | 0 | 0 |
| attack-signed | 3 | 0, 0, 0 | 0, 0, 0 | 0 | 0.0% | 394 | 0 |
| replay-unsigned | 3 | 0, 0, 0 | 4, 6, 4 | 24 | 0.0% | 0 | 0 |
| replay-signed | 3 | 0, 0, 0 | 0, 0, 0 | 0 | 0.0% | 396 | 0 |

Columns: *Cars braking hard*: cars that commanded more than 3 m/s² of braking without
having crashed. *Safety send worst*: longest time any car took from an app's write of a
safety message to the radio. In C that is the time spent waiting in the shared queue.
*Control deadlines missed*: 100 Hz control updates where the car's command did not
arrive before the next update. *Forged or replayed messages dropped*: signed messages
that failed the signature check, plus genuinely signed ones more than 1 s old.

Notes on the numbers:
- *relay-multihop*'s worst send (1788 µs) is one message on one car in one run; the other
  two runs peaked at 76 and 83 µs. Eight virtual machines share one Mac, so a car can be
  paused by the host now and then. The kernel traces below separate host pauses from QNX.
- In *C*, safety copies being passed on wait in the same queue as map tiles. A copy that
  has already waited more than 1 s is no longer sent (every other car would drop it as too
  old); about 1,200 per run were held back that way, and a few dozen that left just under
  the limit arrived over it, which is the small number in that column.
- The table changed from the first published version after three bugs were found by
  rerunning everything (see *Bugs found by these experiments* below). B now crashes 2 cars
  in every run (was 4, 2, 2) and C 4–5 (was 8), because old relayed copies no longer jam
  C's single queue. The conclusions are the same.

## What the kernel traces show (car 1, busy-car runs, 8 s each)

`TRACE_CAR=1 fleet/run.sh ...` records a QNX kernel trace (`tracelogger`) on car 1; the
host decodes it with `traceprinter`; `tools/trace_report.py` reports:

**A: QNX as designed**
```
kernel trace runs/trace-A/car1.trace.txt: 8.01 s on one CPU
  relayd's request thread ran at: priority 12: 389x, priority 30: 874x, priority 45: 161x
  longest wait for the CPU by that thread: 0.051 ms (CPU held by relayd/relay-txq); waits over 5 ms: 0
  driver (100 Hz control loop) longest single block: 49.768 ms; blocks over 20 ms: 5 (held up inside QNX by relayd waiting for the CPU: 0; waiting for sensor data from outside: 5)
  CPU share: maker_a/maker_a-busy 78.9%, procnto-smp-instr/idle_cpu_0 19.1%, io-sock/virtio_mmio0 irq 78 0.5%, carlink/tid1 0.2%, relayd/relay-rx 0.2%, io-sock/resmgr chan 1 0.2%
```

**B: priority inheritance off**
```
kernel trace runs/trace-B/car1.trace.txt: 8.02 s on one CPU
  relayd's request thread ran at: priority 10: 862x, priority 45: 1x
  longest wait for the CPU by that thread: 399.639 ms (CPU held by maker_a/maker_a-busy); waits over 5 ms: 16
  driver (100 Hz control loop) longest single block: 399.642 ms; blocks over 20 ms: 15 (held up inside QNX by relayd waiting for the CPU: 15; waiting for sensor data from outside: 0)
  CPU share: maker_a/maker_a-busy 79.2%, procnto-smp-instr/idle_cpu_0 19.3%, io-sock/virtio_mmio0 irq 78 0.4%, relayd/relay-rx 0.2%, carlink/tid1 0.2%, io-sock/resmgr chan 1 0.1%
```

How to read it:
- With inheritance, relayd's request thread runs at the priority of whoever is asking:
  30 for the driver/ChainBreak, 12 for Maker A, 45 for its own radio thread's pulses.
  Maker A's busy thread (priority 20) took 79% of the CPU, yet the driver was never held
  up by relayd: the longest the request thread ever waited for the CPU was 0.05 ms.
- Without inheritance, the same thread stays at its own priority 10. Every time the
  driver asks Relay something (each 100 Hz tick), the request waits until Maker A's
  400 ms burst ends. 15 times the driver's control loop froze for up to 400 ms. That's a
  classic priority inversion, shown directly by the kernel.
- In A, the driver's 5 blocks over 20 ms were waits for sensor data from the simulator,
  which was itself slowed by 8 virtual machines spinning their CPUs on one Mac.

## Bugs found by these experiments

Rerunning the whole suite after the security changes found three bugs, all fixed:
1. **A car could freeze at the end of a run.** If carlink (the car's hardware link) exited
   before relayd read the end of the vehicle data, relayd's priority-25 thread retried the
   failing read forever, above the network stack and SSH. carlink's own network thread
   (priority 50) had the same flaw when the simulator closed. Both now stop instead of
   retrying, and the car's start script stops programs in order (apps first, carlink last).
2. **Broadcast storm under load.** relayd remembers recent messages so each is passed on
   only once. Its table had one entry per slot; Maker A's traffic filled it, live entries
   were overwritten, and a warning whose entry was lost looked new again on its next copy:
   delivered and relayed again. In one busy run 6 cars each relayed about 3,000 copies. The
   table is now 4-way (8,192 entries) and only replaces its oldest entry.
3. **relay_guard could restart relayd in a tight loop** if relayd kept dying at start (for
   example, with its devices gone). It now waits longer after each quick death, up to 1 s.

## Takeaways

1. A car-to-car warning turns an 8-car pile-up into a single crash, including when the
   warning has to hop car to car.
2. Relay keeps that true when the car is busy: an app hogging the CPU and flooding the
   radio changed nothing (1 crash, safety send under 0.3 ms).
3. Both protections matter, and each is visible in the numbers: without priority
   inheritance the control loops freeze (78% of deadlines missed, 2 crashes); without
   urgency levels the warning waits up to 4 seconds behind map tiles (4–5 crashes).
4. Relay recovers from its own crash without the cars noticing (1 crash, as normal).
5. Signing turns a forged-warning attack that made 5–6 cars brake hard into nothing, and
   the signed send time does the same for a replayed genuine warning (4–6 cars braking
   without it, none with it).
