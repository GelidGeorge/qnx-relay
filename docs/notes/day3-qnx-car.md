# Day 3: the car software on QNX

Each car is a QNX 8.0 virtual machine running two processes:

```
 driver (SCHED_FIFO 30)            reads sense + lidar, writes brake/throttle
   |  open/read/write  (QNX message passing; blocked reads, no polling)
 carlink (resource manager)        /dev/vehicle/sense   /dev/vehicle/lidar
   |                               /dev/vehicle/control /dev/radio
   |  network thread (SCHED_FIFO 50) -> pulse -> dispatch thread replies to blocked readers
   |  UDP
 world simulator (host)            physics, lidar in fog, radio channel
```

`carlink` is the only part that knows about the simulator. On a real car it would be
replaced by real lidar, wheel-speed, brake and radio drivers presenting the same devices,
and `driver` (and Relay, next) would not change.

QNX features used: resource managers (`resmgr_attach`, custom open-file state per
reader), deferred replies (`_RESMGR_NOREPLY` + `MsgReply`) so a read blocks until new
data instead of polling, an unblock handler so an interrupted reader is released with
`EINTR`, pulses (`pulse_attach`, `MsgSendPulse`) from the network thread to the dispatch
thread, `SCHED_FIFO` priorities, `waitfor` in the start script.

## Result: same pile-up, now driven by QNX

`fleet/run.sh sim/scenarios/fog_pileup.json LABEL human|aeb` on 8 QNX cars (Apple Hypervisor):

| Drivers | Cars crashed | Impacts | Decision time on each car (update in → command out) | Missed deadlines |
|---|---|---|---|---|
| Humans | 8 of 8 | all ~80 km/h | mean 32 µs, worst 419 µs | 0 of 9,608 |
| Lidar automatic braking | 8 of 8 | 74-80 km/h | mean 31 µs, worst 324 µs | 0 of 9,608 |

Same collisions, at the same times, as the host-side test cars (`docs/notes/day2-simulator.md`),
so the C logic matches. Simulator→car→simulator round trip: 99th percentile 1.3-1.5 ms.

Radio check: `echo hello-from-car-1 > /dev/radio` on car 1 was received by all 7 other
cars; reading `/dev/radio` on car 2 returned the frame with signal strength (-53 dBm),
length and payload.

Reproduce:

    ./fleet/fleet.sh up 8
    ./fleet/run.sh --deploy
    ./fleet/run.sh sim/scenarios/fog_pileup.json day3-human human
