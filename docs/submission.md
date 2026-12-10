# Submission kit: video script and Devpost text

Category: **Automotive & Mobility**. Bonus entries: **Best Codelab / Tutorial**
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
Relay is a vehicle-to-vehicle (V2V) message layer and protocol that runs on each car's QNX
8.0 computer. Its one job is to let cars from different makers talk to each other in a
shared way: who is near, what they report, how urgent it is, and whether the message can be
trusted. It is not a self-driving system and not a perception system: it does not steer,
and every car decides for itself what to do with a message. The safety app (ChainBreak) and
the driving program described below are example apps that exercise the layer on real QNX
and measure it; they are not a product. We have no cars and no V2X radios: the road,
sensors and radio are simulated, and every piece below runs on QNX 8.0.

**Relay, the message layer** (`relayd`, a QNX resource manager at `/dev/relay`, and the C
library `librelay`):
- **Any app can talk car to car.** `relay_open`, `relay_subscribe`, `relay_send`,
  `relay_recv`. A registry of message types: standard ones (hazard, manoeuvre, beacon) and
  ranges car makers own for their own messages (`0x8000+`).
- **Messages go out in order of urgency.** Safety messages are sent at once, inside the
  sending app's call, at its priority (QNX priority inheritance). Normal messages wait in a
  queue behind them; bulk data waits behind both and is rate-limited, so one app flooding
  the radio can't crowd out the rest.
- **Only safety apps may send safety messages**, enforced by the QNX kernel through the
  custom ability `relay/safety`. Car-maker apps run as ordinary users and are refused.
- **Messages hop car to car** down the line (up to 8 hops), each copy counted once.
- **A warning says when it is over.** The car that warned sends an all clear
  (`HAZARD_OVER`) when its own lidar no longer sees the danger; the cars it warned drop the
  warning and drive on if their own lidar agrees. Only the car that warned can end its
  warning, so relayd keeps the car's id while a warning is out and across a restart.
- **Every message is authenticated**; forged, changed or replayed messages are dropped. Two
  modes: one key shared by the fleet (HMAC-SHA256; used for the recorded results), or a
  private key and certificate per vehicle (ECDSA P-256, `relayd -c`), which also drops
  made-up certificates, a car speaking under another car's id, and revoked cars.
- **It does not depend on one kind of sensor.** Every beacon says which forward sensors the
  car has (lidar, radar, camera) and how far they see right now; every warning says what
  evidence is behind it (lidar, radar, camera, wheel sensor, the car's own state, its
  driver). Relay carries this; each car's own software decides what it is worth. Here only
  lidar, wheel and own-state evidence are produced and tested: radar and camera are fields
  in the protocol, and no radar or camera software exists in the repository.
- **Every car says where it is without GPS.** Ten beacons a second carry each car's speed and
  the gaps its lidar measures ahead and behind. Matching the same gap measured from both ends
  tells every car which car is ahead, how many cars are between, and how far away a message
  came from: its place in the queue.
- **Privacy:** each car's id changes every minute (`relayd -r`).

**Negotiated manoeuvres** (`car/src/manoeuvre.c`): cars agree on moves with five messages,
REQUEST, ACCEPT, REJECT, CANCEL and DONE.
- *Lane change:* a car whose lane is blocked asks the next lane for a gap. Each car there
  decides for itself, using its own lidar: ACCEPT (I'll speed up, or I'll slow down) or
  REJECT with a reason (no room ahead, traffic behind me, I'm braking, not safe now). The
  asking car moves only when its own lidar sees the gap; an ACCEPT is never enough.
- *Overtaking:* before pulling out, the car asks the oncoming lane. Oncoming cars answer
  REJECT "I'm in that lane", with their speed; their signal strength gives a rough
  distance, and the car waits until they have passed. The car behind it answers ACCEPT
  "I'll keep room for you to drop back into, and won't overtake meanwhile". The car checks
  its rear lidar, and with the clear-road rule (India's driving regulations 2017, reg.
  14(5)) it pulls out only when it can see enough empty road for the whole pass. Silence is
  never permission: the car still needs its own lidar to see the lane clear. Once it's
  out, oncoming cars that hear "passing" slow down.
- *Requests to the cars behind:* KEEP DISTANCE (20 m, say: a heavy load), STOP (a level
  crossing ahead) and FOLLOW ME (a convoy). They pass car to car down the queue; each car
  answers ACCEPT with what it will do ("keeping 33 m", "stopping in 125 m") or REJECT with
  why ("too fast to stop in what I can see", "my risk advisor says no", "I'm braking").
  The asking car sees every answer grouped by car, nearest first (`relay_request_*`).

**Pairing and private convoy groups** (`car/src/relay_group.c`, in `librelay`): cars that
know the same code form a group on the same radio.
- *Private messages:* one encrypted copy reaches every member (X25519 key agreement per
  pair of members, AES-256-GCM). Cars outside the group pass the messages on but can't read,
  change or replay them, or tell who is in the group.
- *Radar:* each member privately shares its name, speed and lane; Relay's lidar positioning
  of those messages gives every member a table of the others: ahead or behind, distance,
  cars in between.
- *Built on it:* `convoy`, an app where the lead car sends private orders and sees which
  members acknowledged. It runs as an ordinary user and can never send a safety message.

**The decision layer** (`car/src/decide.c`, `car/src/advisor.c`): how each car answers,
in two parts.
- *Rules*, in the driving program: hard limits from the car's own sensors (never closer
  than it can stop from, never faster than it can stop within what it sees). Final say.
- *A risk advisor*, a small neural network (5 inputs, 8 hidden, 1 output) in its own QNX
  process at low priority. Trained on earlier fleet runs to predict a crash within 3 s, it
  rates the car's situation and the fastest speed it considers safe. The driving program
  asks it ten times a second by QNX message passing with a 2 ms kernel timeout; priority
  inheritance runs it at the driver's priority while it answers. It can only add caution:
  if it's late, wrong or dead, the rules decide alone.

**ChainBreak, the safety app** (`car/src/chainbreak.c`):
- A car whose lidar sees danger (a stopped truck, hard braking, a crash) warns the cars
  behind. Each car brakes for its own place in the queue, so the line stops in order
  instead of piling in.
- A vehicle that has broken down in its lane says so by radio. Each car behind decides what
  to do: with the vehicle's position unknown and its own lane blocked, it slows to a speed
  it can stop from within what it sees.
- A car whose wheel hits a pothole that no lidar or camera can see (under rainwater) warns
  the cars behind in that lane; they slow to 30 km/h before it.
- The rule throughout: a message can only make a car more careful. No message can make a
  car speed up into something, change lane or brake with someone close behind; each car's
  own sensors decide.

**The car's driving software** (`car/src/driver.c`, `car/include/driving.h`): a control loop
on QNX that reads the car's sensors (`/dev/vehicle/sense`, `/dev/vehicle/lidar`), decides
speed, braking, lane changes and overtaking, and writes the controls
(`/dev/vehicle/control`) 100 times a second, with a new lidar scan 20 times a second. It can drive like a person (reaction time,
limited sight in fog) with or without Relay, so each feature can be measured both ways.

**Maker A** (`car/src/maker_a.c`): an example car maker's app that shares road-grip reports
and map tiles over Relay, and can hog the CPU and flood the radio to prove it never delays
safety.

**The test bench:** 8 QNX 8.0 cars, each its own virtual machine on one laptop (Apple
Hypervisor, patched QEMU). A world simulator on the host plays the physical world the cars
live in: the road, other vehicles' motion, lidar returns in fog and the shared radio
channel. It talks to each car only through `carlink`, which presents it to the car software
as QNX devices (`/dev/vehicle/*`, `/dev/radio`), so the car software would not change on
real hardware. Replay pages (2D and 3D) and a QNX kernel-trace report show what happened.

### Results
**The drive** (`./demo.sh`): 12 QNX-enabled cars, 32 s of fog with overtaking, a convoy
(FOLLOW ME, KEEP DISTANCE, STOP) with a private group, a pothole, a broken-down car, a cow
that walks off the road (the all clear), three busy cars and every fault injected on one
car. Three runs each on 10 December 2026: **10 of 12 cars crash without Relay, every time;
none with it.** With Relay, FOLLOW ME was rejected (too fast for what each car's lidar
sees), KEEP DISTANCE and STOP accepted, the car that stopped for the cow said all clear and
the cars behind it drove on, and relayd on the faulted car came back 4-5 ms after being
killed and 14 ms after crashing.

The single-feature experiments (8 cars):
8 of 8 cars crash without Relay; 1 of 8 with it, also when the radio reaches only two
cars, and also when a car maker's app hogs every CPU. Turning off priority inheritance
froze control loops for up to 400 ms and caused 2 crashes (kernel-trace proven). Crashing everything at
once on every car (relayd killed and crashed, a car maker's app hogging the CPU, crashing, grabbing memory,
trying the controls and flooding the radio) still gives 1 crash; that test found four holes, all fixed. A
35-check protocol conformance test passes 35 of 35. Relay restarts after a crash with apps reconnecting in
about 12 ms. Crash site on a two-way road: 8 crashes without Relay, 1 with it (a tailgater takes
the hard shoulder; oncoming cars slow for debris in their lane). Forged warnings: 6-7
cars brake hard without signing, 0 with it. Replayed genuine
warnings: 4-6 cars brake hard without signing, 0 with it. Overtaking in fog, where the
driver sees only 35 m of the oncoming lane: 4 crashes without Relay, 0 with it (oncoming
cars answer "I'm in that lane"). A pothole hidden under rainwater: 6 cars hit it at 80 km/h
without Relay, 1 with it (the first car's wheel feels it; the rest cross at 30). Every number
is from at least 3 runs on the 8 QNX-enabled cars, and each feature has a switch to turn it off and
measure it.

A vehicle broken down in the lane in fog, seven cars behind it: all 7 crash and the vehicle
is hit without Relay; with Relay, where the vehicle itself warns, nobody crashed in 7 of 7
runs.

Per-vehicle certificates (one run each): 132 forged warnings signed with a certificate the
attacker made itself were dropped, 0 cars braked; 114 warnings sent by a real car under
another car's id were dropped; a car that lies under its own id is accepted, as it must be
(5 cars brake, the sense check ends it), and after its certificate is revoked all 799 of its
messages are dropped. A signature takes about 19 µs and a check about 54 µs on a QNX-enabled car;
the worst safety send stayed between 0.26 and 0.63 ms; the radio channel was busy 14.7% of
the time instead of 6.1%.

A private convoy group of 4 cars with a stranger driving between them: every member found
the other three and placed them on its radar, both private orders were acknowledged by all,
and the stranger saw about 400 private messages and opened none (3 runs). Convoy in fog behind a slow truck that asks FOLLOW ME, then KEEP DISTANCE, then STOP:
6 of 7 cars crash without Relay, 0 with it (every car answers what it will do and stops behind the truck). The risk advisor, with a car maker's app burning the CPU above it: every
answer within the 2 ms deadline (9,975 of 9,975, worst 706 µs); with priority inheritance off, 79% came late (worst 16.3 ms),
and the car drove on its rules. It does not reduce the fog pile-up without Relay
(8 crashes with it or without): speed alone can't prevent that crash, and the model learned that too.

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
  physical world (road, other vehicles, lidar returns, radio) is simulated, like a
  hardware-in-the-loop test bench. No V2V radio hardware was used yet; a real radio driver
  would sit behind `/dev/radio` without changing Relay.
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
GelidGeorge: open an issue on the repository, or write to removed+devpost-qnx@gmail.com.
