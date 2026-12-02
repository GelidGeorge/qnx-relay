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
- **Security**: clear road, no hazard; car 8 is hacked and forges "stopped object ahead"
  warnings in the lead car's name for 2 seconds. Without and with signing (`relayd -k`).

Drivers are humans (1.2 s reaction) in every run; "Relay" runs add ChainBreak.

## Table

| Experiment | Runs | Cars crashed (of 8), each run | Cars braking hard | Safety send worst (µs, app → radio) | Control deadlines missed | Forged messages dropped | relayd restarts |
|---|---|---|---|---|---|---|---|
| no-relay | 3 | 8, 8, 8 | 1, 1, 0 | - | 0.0% | 0 | 0 |
| relay | 3 | 1, 1, 1 | 8, 8, 8 | 113 | 0.1% | 0 | 0 |
| no-relay-multihop | 3 | 8, 8, 8 | 1, 1, 0 | - | 0.0% | 0 | 0 |
| relay-multihop | 3 | 1, 1, 1 | 8, 8, 8 | 120 | 0.0% | 0 | 0 |
| A-qnx-as-designed | 3 | 1, 1, 1 | 8, 8, 8 | 444 | 3.0% | 0 | 0 |
| B-no-inheritance | 3 | 4, 2, 2 | 7, 7, 7 | 229 | 77.9% | 0 | 0 |
| C-one-queue | 3 | 8, 8, 8 | 3, 4, 4 | 6488428 | 3.0% | 0 | 0 |
| restart | 3 | 1, 1, 1 | 8, 8, 8 | 305 | 0.2% | 0 | 3 |
| attack-unsigned | 3 | 0, 0, 0 | 7, 5, 7 | 146 | 0.5% | 0 | 0 |
| attack-signed | 3 | 0, 0, 0 | 0, 0, 0 | 0 | 0.0% | 401 | 0 |

Columns: *Cars braking hard*: cars that commanded more than 3 m/s² of braking without
having crashed. *Safety send worst*: longest time any car took from an app's write of a
safety message to the radio. In C that is the time spent waiting in the shared queue.
*Control deadlines missed*: 100 Hz control updates where the car's command did not
arrive before the next update.

## What the kernel traces show (car 1, busy-car runs, 9 s each)

`TRACE_CAR=1 fleet/run.sh ...` records a QNX kernel trace (`tracelogger`) on car 1; the
host decodes it with `traceprinter`; `tools/trace_report.py` reports:

**A: QNX as designed**
```
kernel trace runs/trace-A/car1.trace.txt: 9.02 s on one CPU
  relayd's request thread ran at: priority 12: 403x, priority 30: 986x, priority 45: 182x
  longest wait for the CPU by that thread: 3.269 ms (CPU held by procnto-smp-instr/idle_cpu_0); waits over 5 ms: 0
  driver (100 Hz control loop) longest single block: 66.273 ms; blocks over 20 ms: 4 (held up inside QNX by relayd waiting for the CPU: 0; waiting for sensor data from outside: 4)
  CPU share: maker_a/maker_a-busy 77.5%, procnto-smp-instr/idle_cpu_0 19.0%, carlink/tid1 0.8%, io-sock/virtio_mmio0 irq 78 0.5%, carlink/carlink-net 0.4%, procnto-smp-instr/clock_cpu_0 0.2%
```

**B: priority inheritance off**
```
kernel trace runs/trace-B/car1.trace.txt: 9.02 s on one CPU
  relayd's request thread ran at: priority 10: 1042x, priority 25: 1x, priority 45: 3x
  longest wait for the CPU by that thread: 399.913 ms (CPU held by maker_a/maker_a-busy); waits over 5 ms: 18
  driver (100 Hz control loop) longest single block: 399.918 ms; blocks over 20 ms: 17 (held up inside QNX by relayd waiting for the CPU: 17; waiting for sensor data from outside: 0)
  CPU share: maker_a/maker_a-busy 79.1%, procnto-smp-instr/idle_cpu_0 19.0%, io-sock/virtio_mmio0 irq 78 0.5%, relayd/relay-rx 0.2%, io-sock/resmgr chan 1 0.2%, carlink/tid1 0.2%
```

How to read it:
- With inheritance, relayd's request thread runs at the priority of whoever is asking:
  30 for the driver/ChainBreak, 12 for Maker A, 45 for its own radio thread's pulses.
  Maker A's busy thread (priority 20) took 77% of the CPU, yet the driver was never held
  up by relayd. The worst wait (3.3 ms) happened while the CPU was *idle* inside QNX: the
  virtual machine itself was not running on the Mac. That is a host delay, not a QNX one.
- Without inheritance, the same thread stays at its own priority 10. Every time the
  driver asks Relay something (each 100 Hz tick), the request waits until Maker A's
  400 ms burst ends. 17 times the driver's control loop froze for up to 400 ms. That's a
  classic priority inversion, shown directly by the kernel.
- In A, the driver's 4 blocks over 20 ms were waits for sensor data from the simulator,
  which was itself slowed by 8 virtual machines spinning their CPUs on one Mac.

## Takeaways

1. A car-to-car warning turns an 8-car pile-up into a single crash, including when the
   warning has to hop car to car.
2. Relay keeps that true when the car is busy: an app hogging the CPU and flooding the
   radio changed nothing (1 crash, safety send under 0.5 ms).
3. Both protections matter, and each is visible in the numbers: without priority
   inheritance the control loops freeze (78% of deadlines missed, 2–4 crashes); without
   urgency levels the warning waits 6.5 seconds behind map tiles (8 crashes).
4. Relay recovers from its own crash without the cars noticing (1 crash, as normal).
5. Signing turns a forged-warning attack that made 5–7 cars brake hard into nothing.
