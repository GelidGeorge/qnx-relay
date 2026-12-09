# Day 1 checkpoint: can a fleet of QNX cars run on one Mac? — PASSED

Date: 2026-12-01. Mac: Apple Silicon, 10 cores, 16 GB memory.
Each car is a separate QNX 8.0 virtual machine (QEMU, 1 CPU, 512 MB, same disk image
opened read-only with a throwaway copy per car). Cars talk to the world simulator on
the Mac over UDP. Test: `fleet-timing/ping_car.c` (on each car) + `fleet-timing/fleet_timing.py`
(on the Mac), 10 seconds, simulator ticks at 100 Hz, a warning started at car 1 every
0.5 s and passed car to car down the line.

| Setup | Boot to SSH | Round trip simulator→car→simulator (median / 99th percentile / max) | Lost | Warning ripple, whole line (median / max) |
|---|---|---|---|---|
| 4 cars, Apple Hypervisor (patched QEMU) | 12 s | 0.64 / 1.10 / 1.84 ms | 0 of 4000 | 2.0 / 2.4 ms (4 hops) |
| 8 cars, Apple Hypervisor (patched QEMU) | 12 s | 0.65 / 1.12 / 1.93 ms | 0 of 8000 | 3.9 / 6.7 ms (8 hops) |
| 2 cars, software emulation (TCG, stock QEMU) | 12 s | 1.7 / 6.5 / 17.3 ms | 0 of 2000 | 4.6 / 12.1 ms (2 hops) |

Mac load with 8 cars running: about 25% of one CPU core in total, about 130 MB memory per car.

Decision: build with **8 cars** on Apple Hypervisor. Software emulation also works
(slower, more jitter, still no losses), so judges without an Apple Silicon Mac can run a
smaller fleet. A 100 Hz world step (10 ms) leaves plenty of margin over a ~1 ms round trip.

Note: these times include the Mac-side Python simulator and QEMU's user-mode network,
not only QNX. The QNX-side timing proof (kernel traces) comes on Day 10.

Reproduce:
    ./fleet/fleet.sh up 8
    for i in $(seq 1 8); do ./fleet/fleet.sh cp $i fleet-timing/build/ping_car /tmp/ping_car; done
    python3 fleet-timing/fleet_timing.py 8 10 100 &
    for i in $(seq 1 8); do ./fleet/fleet.sh ssh $i "/tmp/ping_car $i" & done; wait
    ./fleet/fleet.sh down
