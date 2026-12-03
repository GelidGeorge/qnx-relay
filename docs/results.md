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
- **Crash site** (`crash_site.json`): a two-way road in fog, one lane each way plus a hard
  shoulder on the eastbound side. At 4 s a car hidden in the fog crashes 18 m in front of
  car 1: the wreck blocks the eastbound lane and debris lies in the oncoming lane. Car 2
  is tailgating car 1 (8 m gap), so even warned at once it cannot stop behind car 1.
  Cars 7 and 8 come the other way towards the debris. Three versions: no Relay; Relay
  with the shoulder escape switched off (`driver -E`); full ChainBreak.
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

| Experiment | Runs | Cars crashed (of 8), each run | Cars braking hard | Safety send worst (µs, app → radio) | Control deadlines missed | Forged or replayed messages dropped | relayd restarts | Took the shoulder |
|---|---|---|---|---|---|---|---|---|
| no-relay | 3 | 8, 8, 8 | 1, 1, 0 | - | 0.0% | 0 | 0 | 0, 0, 0 |
| relay | 3 | 1, 1, 1 | 8, 8, 8 | 269 | 0.0% | 0 | 0 | 0, 0, 0 |
| no-relay-multihop | 3 | 8, 8, 8 | 1, 1, 0 | - | 0.0% | 0 | 0 | 0, 0, 0 |
| relay-multihop | 3 | 1, 1, 1 | 8, 8, 8 | 529 | 0.0% | 0 | 0 | 0, 0, 0 |
| crash-no-relay | 3 | 8, 8, 8 | 0, 1, 1 | - | 0.0% | 0 | 0 | 0, 0, 0 |
| crash-relay-no-escape | 3 | 3, 3, 3 | 6, 6, 6 | 129 | 0.0% | 0 | 0 | 0, 0, 0 |
| crash-relay | 3 | 1, 1, 1 | 7, 7, 7 | 174 | 0.0% | 0 | 0 | 2, 2, 2 |
| A-qnx-as-designed | 3 | 1, 1, 1 | 7, 8, 8 | 566 | 0.5% | 0 | 0 | 0, 0, 0 |
| B-no-inheritance | 3 | 2, 2, 1 | 6, 7, 6 | 161 | 77.9% | 0 | 0 | 0, 0, 0 |
| C-one-queue | 3 | 5, 5, 5 | 7, 7, 8 | 4242865 | 0.1% | 50 | 0 | 0, 0, 0 |
| A-escape-on | 3 | 1, 1, 1 | 8, 8, 8 | 270 | 0.1% | 0 | 0 | 0, 2, 0 |
| B-escape-on | 3 | 1, 1, 1 | 6, 7, 7 | 334 | 77.9% | 0 | 0 | 1, 2, 3 |
| C-escape-on | 3 | 1, 1, 2 | 8, 8, 8 | 3987331 | 0.6% | 59 | 0 | 2, 2, 2 |
| restart | 3 | 1, 1, 1 | 8, 8, 8 | 200 | 0.0% | 0 | 3 | 1, 0, 0 |
| attack-unsigned | 3 | 0, 0, 0 | 6, 7, 7 | 75 | 0.0% | 0 | 0 | 3, 3, 3 |
| attack-signed | 3 | 0, 0, 0 | 0, 0, 0 | 0 | 0.0% | 401 | 0 | 0, 0, 0 |
| replay-unsigned | 3 | 0, 0, 0 | 4, 4, 4 | 0 | 0.0% | 0 | 0 | 1, 1, 1 |
| replay-signed | 3 | 0, 0, 0 | 0, 0, 0 | 0 | 0.0% | 394 | 0 | 0, 0, 0 |

Columns: *Cars braking hard*: cars that commanded more than 3 m/s² of braking without
having crashed. *Safety send worst*: longest time any car took from an app's write of a
safety message to the radio. In C that is the time spent waiting in the shared queue.
*Control deadlines missed*: 100 Hz control updates where the car's command did not
arrive before the next update. *Took the shoulder*: cars that could not stop in time
and steered onto the hard shoulder, each run. *Forged or replayed messages dropped*: signed messages
that failed the signature check, plus genuinely signed ones more than 1 s old.

Notes on the numbers:
- **Shoulder escape and the busy-car experiments.** A, B and C run with the escape to the
  hard shoulder switched off (`driver -E`), so the only difference between them is one
  QNX setting. With escape on (the *-escape-on* rows), cars that get the warning too late
  swerve onto the shoulder instead of crashing: B drops to 1 crash and C to 1–2. The
  control loops still freeze in B (78% of deadlines missed); the swerve hides the cost,
  it does not remove the fault.
- **Forged warnings are worse than before.** Without signing, 3 cars in every run now
  swerve onto the shoulder for a hazard that does not exist. With signing, none.
- *relay-multihop*'s and *A*'s worst sends (529 and 566 µs) are single messages; typical
  sends are under 0.1 ms. Eight virtual machines share one Mac, so a car is sometimes
  paused by the host. The kernel traces below separate host pauses from QNX.
- In *C*, safety copies being passed on wait in the same queue as map tiles. A copy that
  has already waited more than 1 s is no longer sent (every other car would drop it as too
  old); about 1,200 per run were held back that way, and a few dozen that left just under
  the limit arrived over it, which is the small number in that column.
- The table changed from the first published version after bugs found by rerunning
  everything (see *Bugs found by these experiments* below). The conclusions are the same.

## What the kernel traces show (car 1, busy-car runs with escape off, about 8 s each)

`TRACE_CAR=1 fleet/run.sh ...` records a QNX kernel trace (`tracelogger`) on car 1; the
host decodes it with `traceprinter`; `tools/trace_report.py` reports:

**A: QNX as designed**
```
kernel trace runs/trace-A/car1.trace.txt: 7.6 s on one CPU
  relayd's request thread ran at: priority 12: 354x, priority 30: 822x, priority 45: 230x
  longest wait for the CPU by that thread: 2.784 ms (CPU held by procnto-smp-instr/idle_cpu_0); waits over 5 ms: 0
  driver (100 Hz control loop) longest single block: 24.327 ms; blocks over 20 ms: 1 (held up inside QNX by relayd waiting for the CPU: 0; waiting for sensor data from outside: 1)
  CPU share: maker_a/maker_a-busy 77.4%, procnto-smp-instr/idle_cpu_0 20.0%, io-sock/virtio_mmio0 irq 78 0.7%, relayd/relay-rx 0.3%, carlink/tid1 0.2%, io-sock/resmgr chan 1 0.2%
```

**B: priority inheritance off**
```
kernel trace runs/trace-B/car1.trace.txt: 7.6 s on one CPU
  relayd's request thread ran at: priority 10: 825x, priority 25: 1x, priority 45: 2x
  longest wait for the CPU by that thread: 400.022 ms (CPU held by maker_a/maker_a-busy); waits over 5 ms: 15
  driver (100 Hz control loop) longest single block: 400.026 ms; blocks over 20 ms: 15 (held up inside QNX by relayd waiting for the CPU: 15; waiting for sensor data from outside: 0)
  CPU share: maker_a/maker_a-busy 77.9%, procnto-smp-instr/idle_cpu_0 19.7%, io-sock/virtio_mmio0 irq 78 0.7%, relayd/relay-rx 0.3%, carlink/tid1 0.2%, carlink/carlink-net 0.2%
```

How to read it:
- With inheritance, relayd's request thread runs at the priority of whoever is asking:
  30 for the driver/ChainBreak, 12 for Maker A, 45 for its own radio thread's pulses.
  Maker A's busy thread (priority 20) took 77% of the CPU, yet the driver was never held
  up by relayd. The request thread's longest wait (2.8 ms) happened while the CPU was
  *idle* inside QNX: the Mac had paused the virtual machine. That is a host delay, not a
  QNX one.
- Without inheritance, the same thread stays at its own priority 10. Every time the
  driver asks Relay something (each 100 Hz tick), the request waits until Maker A's
  400 ms burst ends. 15 times the driver's control loop froze for up to 400 ms. That's a
  classic priority inversion, shown directly by the kernel.
- In A, the driver's one block over 20 ms was a wait for sensor data from the simulator,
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
2. At a crash site on a two-way road, Relay turns 8 crashes into 1: the cars behind stop
   in their slots, a tailgating car that cannot stop takes the hard shoulder (3 crashes
   without that), and oncoming cars slow down for debris in their lane before they can
   see it.
3. Relay keeps that true when the car is busy: an app hogging the CPU and flooding the
   radio changed nothing (1 crash, safety send under 0.6 ms).
4. Both QNX protections matter, and each is visible in the numbers: without priority
   inheritance the control loops freeze (78% of deadlines missed, 1–2 crashes); without
   urgency levels the warning waits up to 4 seconds behind map tiles (5 crashes).
5. Relay recovers from its own crash without the cars noticing (1 crash, as normal).
6. Signing turns a forged-warning attack that made 6–7 cars brake hard (and 3 swerve)
   into nothing, and the signed send time does the same for a replayed genuine warning.
