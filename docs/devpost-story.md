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

## What a car maker gets: an example app on Relay
To show what Relay is for, I built one example app on it, ChainBreak: a car that sees danger ahead warns the cars behind. These runs use 8 QNX 8.0 cars, 3 simulator seeds each (`fleet/experiments.sh`, full table in `docs/results.md`):

| Situation | Cars crashed (of 8) |
|---|---|
| Human drivers, no Relay | 8 every run |
| Lidar emergency braking on every car, no Relay | 8 |
| ChainBreak on Relay | **1**: only the car that hits the obstacle itself |
| Same, over a **real network radio** (UDP broadcasts through QNX io-sock, no simulated radio) | **1** in 3 of 3 runs; 0 bad signatures in 2,667 frames per car |
| Another maker's app hogs every car's CPU and floods the radio | **1**; the safety warning goes out in under 0.5 ms |
| Same, with priority inheritance switched off | 2; control loops frozen up to 400 ms |
| **Crash everything** at once: relayd killed and crashed, an app hogging, crashing, grabbing memory and flooding the radio | **1**, the same as with nothing wrong |

## Security, tested by attacking it
| Attack from a hacked car | Without signing | With Relay's signing |
|---|---|---|
| Forged warnings on a clear road | 6-7 cars brake hard for nothing | all 402 forgeries dropped, 0 cars react |
| Replay of a genuine recorded warning | 4 cars brake hard | all 393 copies dropped as too old |
| Messages changed on the way | | hop tags drop all 743 changed copies |

A custom QNX ability (`relay/safety`) means only apps the car maker allows can send SAFETY messages at all.

## Why a real-time OS, and why QNX
A warning is only useful if it leaves the car on time, and a car's computer is never idle. On QNX the safety path is built from kernel features, not from hope: message passing carries the app's priority into relayd (priority inheritance), so a busy app cannot delay a safety send; resource managers make Relay and the radio plain devices that the kernel protects; a crashed relayd is restarted in milliseconds while apps reconnect. Each claim above is a measurement, and the one-flag test shows what happens without it.

## How I built it
C, built with QNX SDP 8.0 (`qcc`), running on QNX 8.0 QEMU virtual machines on one Mac, one machine per car. QNX features used: resource managers (`/dev/relay`, `/dev/radio`, `/dev/vehicle/*`), message passing with priority inheritance, `SCHED_FIFO` threads and pulses, a custom ability (`relay/safety`) so only safety apps may send SAFETY messages, OpenSSL 3 from the SDP, `TimerTimeout`, `tracelogger`. A Python simulator provides the road, the sensors and the radio. The README lists every file and the QNX feature it uses.

## Honest limits
- The road, the sensors and the radio are simulated. Drivers that offer the same devices could replace the simulator link, but Relay has only been tested in simulation.
- Messages use Relay's own format, not yet the ETSI (CAM, DENM) or SAE J2735 standards.
- Relay does not resend lost frames; delivery falls with loss, as the table shows.
- Round trips include the laptop's virtual network, so they are upper bounds.

## Try it
- Codelab: build a car-to-car app on Relay in four calls, `docs/codelab-car-to-car-app-on-relay.md`
- Codelab: a 12-car QNX 8.0 fleet on one Apple silicon Mac, `docs/codelab-qnx-fleet-on-apple-silicon.md`
- Developer guide and protocol: `docs/relay-developer-guide.md`, `docs/relay-protocol.md`

## What's next
Relay's own message format exists so the transport could be measured first. Next: carry the standard ETSI messages (CAM, DENM) inside Relay, use the standard security envelope (ETSI TS 103 097), and run on real radios. **Contributions are welcome:** open an issue or a pull request.

## Use of AI
I built this with Claude (Anthropic) through Claude Code as a coding partner: it wrote much of the code and documentation from my direction, ran the experiments on the QNX fleet and helped debug. Every number above was measured on the QNX virtual machines, and the scripts to reproduce each one are in the repository.

## New during the submission period
All of it: the repository's first commit is 1 December 2026.

Code (Apache 2.0): https://github.com/GelidGeorge/qnx-relay
