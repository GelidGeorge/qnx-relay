# Submission kit: video script and Devpost text

Category: **Automotive & Mobility**. Bonus entry (one per project is allowed; pick one on the form): **Best Codelab / Tutorial**
(three codelabs: docs/codelab-qnx-fleet-on-apple-silicon.md, run a fleet of QNX 8.0
computers on a Mac; docs/codelab-safety-service-on-qnx.md, a safety service a busy or
broken app can't delay; docs/codelab-car-to-car-app-on-relay.md, build a car-to-car app on
Relay) and **Best use of QNX-specific Technologies**.

Video rules: under 3 minutes, public on YouTube, no copyrighted music, no third-party
logos or trademarks on screen. Use plain screen recordings of our own terminal and replay
page; no music.

## The videos

Video 1 is the Devpost video: one drive through fog with 12 QNX-enabled cars, then how
Relay and QNX make it safe (under 3:00; narration script `viz/video/voice/v1-script.txt`,
preview with a stand-in voice in `video/preview-relay-1-the-drive.mp4`). Video 2, building
on Relay (for car makers), goes in the description as a link. Rendered from code
([how](video-shots.md)).

## Devpost description (paste and adjust)

Project name: **Relay: car-to-car messaging for QNX**. Tagline: *Cars can't see through
fog. They can talk through it.*

### Inspiration
Fog pile-ups on north Indian expressways, and India's August 2026 draft rule for
vehicle-to-vehicle radios. The radio is coming; what decides whether it saves lives is
whether a warning still goes out on time when the car's computer is busy with everything
else. That is exactly what QNX promises: not only that code runs, but when.

### What it does
Relay is the part of a car's software that talks to other cars: a QNX 8.0 service
(`relayd`, a resource manager at `/dev/relay`) and a C library (`librelay`) any car maker's
app can use. It is not a self-driving system: it carries messages, and each car decides
for itself what to do with them.

- **Warnings hop car to car.** The car that sees a stalled truck in fog warns every car
  behind it within milliseconds, through up to 8 hops; each car brakes for its own place
  in the queue. When the danger is gone, the car that warned says all clear.
- **No app can delay a safety warning.** Safety messages go out inside the sending app's
  own call, at its priority (QNX priority inheritance), ahead of normal and bulk data.
  Only apps holding the QNX ability `relay/safety` may send them; car makers' apps run as
  ordinary users and are refused by the kernel.
- **Every message is signed** (a fleet key, or a certificate per car): forged, changed or
  replayed messages are dropped.
- **Position without GPS.** Each car's lidar measures the gaps ahead and behind; matching
  the same gap seen from both ends tells every car its place in the queue.
- **Cars negotiate.** KEEP DISTANCE, STOP, FOLLOW ME and overtaking requests; every car
  answers ACCEPT with what it will do, or REJECT with why. Silence is never permission.
- **Private convoy groups**: encrypted for the group, passed on unread by other cars.
- **Two radios, one Relay.** The bench radio is simulated (range, loss, a shared channel).
  The network radio, `radio_net`, is a QNX driver that presents the same `/dev/radio` and
  sends every message through QNX's own network stack (io-sock) on a network card, as it
  would on a Wi-Fi or 802.11p radio card. relayd does not change between them.

### Results
Measured on QNX 8.0 cars (QEMU virtual machines on one Mac), 3 runs each:

| Scenario | Cars crashed without Relay | With Relay |
|---|---|---|
| The drive: 12 cars in fog, overtaking, a convoy, a pothole, a broken-down car, busy apps, every fault on one car | **10, 10, 10** | **0, 0, 0** |
| Fog pile-up behind a stalled truck, 8 cars | 8 | 1 (the car that meets the truck) |
| The same over the real network radio (`radio_net`, QNX io-sock) | 8 | 1, in 3 of 3 runs |
| Overtaking in fog on a two-way road | 4 | 0 |
| A broken-down car in the lane that warns by radio | 8 | 0 (7 of 7 runs) |

Why QNX, measured:
- **Priority inheritance:** with a car maker's app hogging the CPU, relayd serves the
  safety app at its priority; switch inheritance off with one channel flag and the kernel
  trace shows control loops frozen for up to **400 ms**, and 2 cars crash instead of 1.
- **Fault isolation:** relayd killed and crashed, and a car maker's app spinning, crashing,
  grabbing memory and flooding the radio, on every car at once: **1 crash, the same as with
  no faults.** relayd is back 4-5 ms after being killed. This test found four holes, all
  fixed (an app could take priority 63, the controls were writable, no radio rate limit,
  a half-dead relayd).
- **A 35-check protocol conformance test** passes on QNX over both radios.

**Check the numbers yourself:** `./check.sh` recounts every crash number from the bundled
recordings in a few seconds, on any computer; `./check.sh qnx` also builds the car
software with the QNX SDP and runs the conformance test on QNX cars.

### How I built it
C on QNX 8.0 with the SDP 8.0 toolchain (`qcc`, GCC 12.2): resource managers, message
passing with priority inheritance, pulses, `TimerTimeout`, `SCHED_FIFO` priorities,
process supervision, QNX abilities (`procmgr_ability_create`, `iofunc_client_info_able`),
OpenSSL `libcrypto`, `tracelogger`. Host side in standard-library
Python. QNX runs in QEMU aarch64 virtual machines; I patched QEMU (GPL-2.0, local only) so
QNX boots under Apple's Hypervisor at full speed instead of software emulation.

### Challenges
- QNX would not boot under the Mac's hypervisor: four separate causes (interrupt
  controller feature bit, store-with-writeback emulation, Apple's in-kernel interrupt
  controller, 1 ms timer lateness).
- Telling "who is ahead" without GPS: identical spacing makes the car behind look like the
  car ahead. Real traffic gaps differ, and two cars measuring the same gap agree to centimetres.
- 64-bit receive ids in QNX 8 and unblock pulses carrying the waiting client's id.
- Separating QNX delays from host delays: the kernel trace shows whether a late thread was
  waiting for the CPU inside QNX or waiting for data from outside.

### What's next
The standard message encodings (SAE J2735 / ETSI CAM and DENM; Relay's messages already map
one to one, see docs/relay-protocol.md); a sending limit that follows how busy the channel
is (ETSI DCC); sending to an area on the map; real vehicle-to-vehicle radio drivers behind `/dev/radio`; the IEEE 1609.2 certificate
format with pseudonym certificates and a revocation list distributed on the air; apps that
act on another car's reported sight distance; radar and camera evidence from real
perception software; multi-lane ordering; and running ChainBreak against recorded
real-world lidar.

### Evidence of QNX use
Everything under `car/` is C built with the QNX SDP 8.0 toolchain and runs on QNX 8.0 (8 QEMU
virtual machines). Where to look:

| File and function | QNX feature | Where it shows |
|---|---|---|
| `car/src/relayd.c`: `main`, `io_read`, `io_write`, `io_devctl`, `io_unblock` | Resource manager at `/dev/relay` (`resmgr_attach`, `iofunc_*`, `dispatch_*`), one OCB per app, deferred replies | Video 1, scene "relayd.c"; `pidin` on car 1 |
| `car/src/relayd.c`: `main` (`ChannelCreate`, `dispatch_create_channel`) | Message passing with priority inheritance; `-I` sets `_NTO_CHF_FIXED_PRIORITY` to switch it off for the experiment | Video 1, scene "why QNX": with inheritance relayd waits 66 µs at most, without it 400 ms |
| `car/src/relayd.c`: `rx_thread`, `sense_thread`, `tx_thread` | `SCHED_FIFO` threads at chosen priorities; pulses (`pulse_attach`, `MsgSendPulse`) | `pidin`: relay-rx 45, relay-sense 25, relay-txq 22 |
| `car/src/relayd.c`: `may_send_safety` | QNX custom ability `relay/safety` (`procmgr_ability_create`, `iofunc_client_info_able`): only safety apps may send safety messages | `car/run_car.sh` starts Maker A as an ordinary user (`on -u qnxuser`); its log says "Relay refused its safety message (EPERM)"; `relay_selftest` checks it |
| `car/src/relayd.c`: `make_tag`, `rx_thread` | Signing with the SDP's OpenSSL 3 `libcrypto`; replays dropped | Video 1, scene "relaying and checking"; `fleet/experiments.sh` forged, replayed and tampered rows |
| `car/src/relay_cert.c`: `relay_sign`, `relay_verify`, `relay_cert_check` | Per-vehicle ECDSA P-256 signatures and certificates with the SDP's OpenSSL 3 `libcrypto` (`relayd -c`) | `fleet/experiments.sh` rows `cert-*`; `runs/sec-cert-*` |
| `car/src/radio_net.c` | `/dev/radio` on a real network interface: a resource manager over io-sock UDP broadcasts, receive thread at `SCHED_FIFO` 45, writes sent in the caller's own call | `FLEET_RADIO=net ./fleet/fleet.sh up 8`; `./check.sh qnx`: 35 of 35 over it |
| `car/src/carlink.c` | Four more resource managers: `/dev/vehicle/sense`, `lidar`, `control`, `/dev/radio`; controls and raw radio root only | Every run |
| `car/src/librelay.c`: `relay_send`, `relay_recv` | `TimerTimeout` kernel timeouts on message passing, no polling | `relay_selftest` |
| `car/src/relay_guard.c` | Supervision and restart (`posix_spawn`, `waitpid`) | `fleet/experiments.sh`: apps reconnect about 12 ms after relayd is killed |
| `env/set-app-priority-ceiling.sh` | Boot image rebuilt with `procnto -P 21` (`mkifs`): ordinary users capped below every safety program | `fleet/fleet.sh up` |
| `car/src/relay_chaos.c` | Fault-isolation test as an ordinary user: `/proc/PID/as`, signals, `setrlimit`, priorities | `fleet/experiments.sh` |
| `car/src/advisor.c`, `car/src/decide.c`: `advisor_ask` | A neural network as its own process: `name_attach` / `name_open`, `MsgSend` with a 2 ms `TimerTimeout`, priority 12 inheriting the driver's 30; `-I` turns inheritance off | `fleet/experiments.sh` rows `advisor-busy*`: 100% in time vs 79% late |
| `tools/trace_report.py`, `fleet/run.sh` | QNX kernel traces (`tracelogger` on the car, `traceprinter` on the host) analysed for priorities and waits | Video 1, scene "why QNX": the two trace reports |
| `env/make-image.sh`, `env/qnx-env.sh`, `car/Makefile` | `mkqnximage --type=qemu`, `qcc -Vgcc_ntoaarch64le` (GCC 12.2), SDP 8.0 | Build and run, below |

The full table, with every file, is in README.md under "Evidence of QNX use".

### New during the submission period
All of it. The repository's first commit is December 1, 2026, after the November 2 start; no
earlier code was reused.

### Honest limits
- Tested on a bench, not on the road. All of the car software runs on QNX 8.0, but the
  road, other vehicles and lidar returns are simulated, like a hardware-in-the-loop test
  bench. The radio is either simulated or `radio_net` over a virtual network card, where a
  small relay on the Mac copies each frame to every other car (no range or loss). No radio
  hardware was used. A plain network card reports no signal strength, so with `radio_net`
  cars are placed by lidar gaps alone.
- The recorded results use one key shared by the fleet. Certificate mode gives each
  vehicle its own key; it follows the approach of IEEE 1609.2 but is not that standard: own
  certificate format, one certificate per car (no pseudonyms), and the revocation list is a
  file, not distributed on the air. Replay checks rely on the cars' clocks being in step.
- Radar and camera exist as protocol fields only. No app acts on another car's reported
  sight distance yet.
- The broken-down vehicle result needs that vehicle to run Relay with its computer and
  radio working. When what blocks the lane cannot warn (the stalled truck), the first car
  to see it still crashes: 1 of 8.
- Positions without GPS work for cars in a line in the same lane. Oncoming cars are known to
  be there but not where; busy multi-lane traffic is future work.
- Each result is from 3 runs unless stated; the certificate attack results are one run each. The "crash everything at once" test gives 1 crash with Relay
  and 2 without: too close to claim a difference.
- Private groups are keyed from a shared code that must be long and random; production
  would use a password-authenticated key exchange or per-vehicle certificates to join.
- The risk advisor is small and trained only on simulated runs. It helps the car answer
  requests with more caution and flags most crashes about 2.5 s ahead on held-out runs,
  but it does not cut the number of crashes in our scenarios. Relay does that.
- Drivers follow a simple model of human reaction and braking; different settings would
  give different numbers, but the same settings are used with and without Relay.

### Use of AI
I designed and built this with Claude (Anthropic) as a coding partner, through Claude Code:
it wrote much of the code and documentation from my direction, ran the experiments on the
QNX fleet and helped debug QNX boot and timing problems. Every result was measured on the
QNX-enabled cars, not written by hand, and the scripts to reproduce each one are in the repository.
Inside the car, the "AI" is the risk advisor: a tiny neural network I trained on the fleet's
own runs (`tools/train_advisor.py`, plain Python), running on QNX. No cloud model is involved
when a car drives.

### Build and run
QNX SDP 8.0 (QNX OS 8.0.0); target QEMU `virt` aarch64le (`mkqnximage --type=qemu`);
toolchain `qcc -Vgcc_ntoaarch64le` (GCC 12.2). Instructions: README.md → "Try it".

### Contact
GelidGeorge: open an issue on the repository.
