## Inspiration
Cars that can't see each other can still talk. Every car maker builds its own apps, but they all need the same thing underneath: a way to get a message from one car to the cars around it, on time, even when the car's computer is busy. On QNX, that layer can be built from the operating system's own strengths.

## What it does
Relay is a car-to-car messaging platform for QNX-enabled cars: a service on every car (`relayd`) and a small library for apps (`librelay`). Relay carries the message; the app decides what it means.

- **Four calls for a car maker:** `relay_open`, `relay_subscribe` (choose your message types), `relay_send` (urgency and hop limit), `relay_recv` (the message, with where the sender is).
- **Three urgencies on one radio:** a SAFETY message goes out at once, inside the app's own call; NORMAL and BULK wait in paced queues.
- **Passed on car to car:** each car drops copies it has already seen, can check signatures (ECDSA P-256 certificates, `relayd -c`, or a fleet key, `relayd -k`), and stops at the hop limit.
- **Where is the sender, without GPS:** a car's front lidar and the rear lidar of the car ahead measure the same gap; matching gaps puts the cars in order, and the receiver learns ahead or behind, how far, and how many cars are in between.

## Measured on 12 QNX 8.0 virtual machines
`fleet/bench.sh`, full report in `docs/platform-bench.md` (medians):

| Case | Delivered | Round trip, 1 / 6 hops | Time inside Relay |
|---|---|---|---|
| SAFETY, clear radio | 100% | 7.6 / 58.7 ms | 0.14 ms |
| NORMAL, clear radio | 100% | 20.3 / 152.6 ms | 0.09 ms |
| 10% / 30% / 50% of frames lost | 94% / 62% / 20% | about the same | about 0.1 ms |
| Every car 80% busy, SAFETY app above the load | 100% | 8.2 / 66.1 ms | 0.16 ms |

- Once placed, half of the position answers are within 0.3 m; with frames lost, a few are off by one car. At 50% loss, 6 of 11 cars never placed the sender: the weak spot.
- **Why QNX:** a busy app takes 79% of a car's processor; a QNX kernel trace shows Relay's request thread waited at most 0.066 ms. With priority inheritance switched off (one flag), it waited 400 ms.
- **Breaking it:** relayd killed in the middle of a drive is back in 3.7-4.8 ms; crashed, back in 14.0-14.4 ms (`relay_guard`).

## How I built it
C, built with QNX SDP 8.0 (`qcc`), running on QNX 8.0 QEMU virtual machines on one Mac, one machine per car. QNX features used: resource managers (`/dev/relay`, `/dev/radio`, `/dev/vehicle/*`), message passing with priority inheritance, `SCHED_FIFO` threads and pulses, a custom ability (`relay/safety`) so only safety apps may send SAFETY messages, OpenSSL 3 from the SDP, `TimerTimeout`, `tracelogger`. A Python simulator provides the road, the sensors and the radio. The README lists every file and the QNX feature it uses.

## Honest limits
- The road, the sensors and the radio are simulated. Drivers that offer the same devices could replace the simulator link, but Relay has only been tested in simulation.
- Messages use Relay's own format, not yet the ETSI (CAM, DENM) or SAE J2735 standards.
- Relay does not resend lost frames; delivery falls with loss, as the table shows.
- Round trips include the laptop's virtual network, so they are upper bounds.

## What's next
Carry the standard ETSI messages (CAM, DENM) inside Relay, use the standard security envelope (ETSI TS 103 097), and run on real radios. **Contributions are welcome:** open an issue or a pull request.

## Use of AI
I built this with Claude (Anthropic) through Claude Code as a coding partner: it wrote much of the code and documentation from my direction, ran the experiments on the QNX fleet and helped debug. Every number above was measured on the QNX virtual machines, and the scripts to reproduce each one are in the repository.

## New during the submission period
All of it: the repository's first commit is 1 December 2026.

Code (Apache 2.0): https://github.com/GelidGeorge/qnx-relay
