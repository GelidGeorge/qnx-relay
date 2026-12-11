# Relay: car-to-car messaging for QNX

**Relay** is a vehicle-to-vehicle message layer that runs on QNX 8.0: a service (`relayd`,
reached at `/dev/relay`) and a library (`librelay`). Any car maker can build on it: their
apps exchange messages with nearby cars. Relay passes them on from car to car, works out
where each sender is from lidar instead of GPS, signs them, says when a warning starts and
when it is over, and guarantees that **no app, however busy or broken, can delay a safety
warning**.

**ChainBreak** is the example safety app built on it, to test the layer. In dense fog, the
car that sees a stalled truck warns every car behind it within milliseconds, each car
brakes to its own slot in the queue, and when the danger is over the car that warned says
all clear and the others drive on.

Cars also **negotiate**: a car asks the cars behind it to KEEP DISTANCE, STOP or FOLLOW
ME, or asks the oncoming lane before overtaking. Each car's **decision layer** answers
ACCEPT (with what it will do) or REJECT (with why): hard rules from its own sensors, plus a
small neural-network **risk advisor** in its own QNX process that can only add caution. The
asking car sees every answer, grouped by car.

Cars can also **pair**: cars that know the same code form a private convoy group on the
same radio. Their messages are encrypted for the group alone, cars in between pass them on
without being able to read them, and each member gets a **radar** of where the others are.

Every car in the demo is a real QNX 8.0 computer (a QEMU virtual machine) running our C
code. Up to 12 run at once on one Mac (16 GB). We have no cars and no V2X radios, so a
simulator on the host plays the physical world: road, lidar in fog, and the radio between
cars. The software on each car is the real thing.

> Video (under 3 minutes): *link added at submission*

## What Relay is, and is not

- **Relay is a message layer and a protocol, nothing more.** Its one job is to let cars from
  different makers talk to each other in a shared way: who is near, what they report, how
  urgent it is, and whether the message can be trusted.
- **It is not a self-driving system and not a perception system.** It does not steer, and it
  does not decide what a car does with a message. Every car decides that for itself.
- **It does not depend on one kind of sensor.** A car says which forward sensors it has
  (lidar, radar, camera) and how far it sees right now, and every warning says what evidence
  is behind it: lidar, radar, camera, wheel sensor, the car's own state, or its driver.
  In this repository only lidar, the wheel sensor and the car's own state are produced and
  tested; radar and camera are defined in the protocol, and no radar or camera software
  exists here.
- **ChainBreak and the driving program are there to test Relay.** ChainBreak is a small
  safety app, and the driver is a rule-based model of a human driver. They exercise the
  layer on real QNX; they are not a product.
- **Old cars are part of the picture.** A car without Relay hears nothing and says
  nothing. Relay's rule for that: a message can only make a car more careful, and silence
  is never permission.

## The problem

Fog pile-ups kill people every winter on north Indian expressways: one car hits an
obstacle it saw too late, and the cars behind, too close to see or react, follow it in.
India's Ministry of Road Transport and Highways published a draft rule in August 2026
proposing vehicle-to-vehicle radios in new vehicles (standard AIS-230, voluntary from
October 2027, mandatory from October 2028). Relay is *inspired by* that rule; it does not
implement or claim compliance with AIS-230.

A radio that can carry a warning is only half the answer. In a real car, the
software that sends it shares the computer with infotainment, maps and every car maker's
own apps. **A warning that arrives late saves nobody.** That is a real-time problem, and
this is what QNX is for.

## Results (8 QNX-enabled cars, dense fog, stalled truck, 80 km/h, gaps of 15-21 m)

Every row ran 3 times (3 simulator seeds). Full table, method and kernel traces:
[docs/results.md](docs/results.md). Reproduce: `fleet/experiments.sh`.

| What runs on the cars | Cars crashed (of 8) |
|---|---|
| Human drivers, no Relay | **8** every run |
| Lidar automatic emergency braking, no Relay | **8** |
| Relay + ChainBreak | **1**: only the car that hits the truck itself |
| Relay + ChainBreak, radio reaches only ~2 cars (warnings relayed up to 3 hops) | **1** |
| **Crash site on a two-way road**, no Relay: wreck ahead, a tailgater, oncoming cars | **8** |
| Same with Relay + ChainBreak, but no escape to the hard shoulder | 3 |
| Same with full ChainBreak: queue stops, tailgater takes the shoulder, oncoming cars slow for the debris | **1** |
| Relay + ChainBreak, **Maker A's app hogging every car's CPU and flooding the radio** | **1**, safety warning sent in under 0.5 ms |
| Same busy cars, but one QNX setting changed: priority inheritance off | 2: control loops frozen up to 400 ms, 78% of control deadlines missed |
| Same busy cars, but no urgency levels: safety waits behind bulk data | 1, but warnings wait up to 0.83 s behind map tiles instead of under 0.5 ms |
| **Crash everything**, on every car at once: relayd killed and crashed, a car maker's app hogging the CPU, crashing, grabbing memory, trying the controls, flooding the radio | **1**, as with nothing wrong (8 before the fixes this test led to) |
| Relay killed on a car just before the danger | 1: restarted at once, apps reconnect in ~11 ms |
| A hacked car forges warnings on a clear road, no signing | 0 crashes, but 6-7 cars brake hard and 3 swerve onto the shoulder for nothing |
| Same, with Relay's message signing | 0 cars react; all 402 forgeries dropped |
| A hacked car replays a genuine recorded warning, no signing | 0 crashes, but 4 cars brake hard for nothing |
| Same, with signing (signed send time) | 0 cars react; all 393 replayed copies dropped as too old |
| A hacked car changes messages on the way, keeping genuine signatures | 1 (no effect); hop tags drop all 743 changed copies |
| A hacked car **that holds the key** lies about a stopped object | 0 crashes; cars that can see the spot drop the lie (4 cars stop for nothing instead of 5) |
| Radio jammed: half / 90% / all messages lost | 1 / usually 4-8 / 8: never worse than no Relay |
| **Lane 0 blocked ahead, lane 1 busy, an old car without Relay behind**, no manoeuvres | 2: the old car hits the cars queued in lane 0 |
| Same, with the **manoeuvre protocol** (request, accept, reject; move only when the own lidar sees the gap) | **1**: both cars merge out; only the old car crashes, into the wreck |
| Same, a hacked car sends fake "I'm making room" answers, cars that trust them | 3: a side collision |
| Same fake answers, our rule | **1**: no effect |
| **Overtaking in fog** on a two-way road (5 cars): a driver passes a slow car when its lidar sees the oncoming lane clear, but only 35 m of it | **4**: head-on crash, two more oncoming cars pile in |
| Same, asking the oncoming lane through Relay first ("I'm in that lane, coming towards you" holds the pass) | **0**: waits ~10 s for the oncoming cars, then passes |
| Same, but the oncoming cars are old cars without Relay | 4: nobody can answer. Relay can stop a pass, never allow one |
| **Pothole under water** (7 cars, 80 km/h): no lidar or camera sees it, a wheel feels it | **6 of 6** eastbound cars hit it at 80 km/h |
| Same with Relay: the first car's wheel feels it and warns "pothole N m behind me" | **1**: the other 5 cross it at 30 km/h |
| **Convoy in fog** (7 cars) behind a slow truck that stops at a level crossing, no Relay | **6** |
| Same with Relay: the truck asks FOLLOW ME, KEEP DISTANCE 40 m, then STOP 90 m ahead; every car answers ACCEPT with what it will do | **0**: every car stops behind the truck |
| Same, plus the neural-network **risk advisor** on every car | 0 |
| Risk advisor (priority 12) with Maker A burning the CPU above it (priority 20) | all 9,975 answers within the 2 ms deadline, worst 706 µs |
| Same, priority inheritance off | **79% late** (worst 16.3 ms): the cars drove on their rules alone, 0 crashes |
| **Private convoy group** (5 cars): 4 members paired by a code, a stranger driving between them; the lead sends 2 private orders | every member finds the other 3 and its radar places them (ahead or behind, metres, cars between); both orders acknowledged by all 3; the stranger sees about 400 private messages and opens **0** |
| **A broken-down vehicle in fog** that runs Relay (it stands in the lane, 7 cars follow), no Relay | **8**: all 7 followers crash, the vehicle is hit |
| Same with Relay: the vehicle sends "I have broken down in this lane"; each car behind decides what to do with it | **0** in 7 of 7 runs: every car slows before it can see anything; the first takes the hard shoulder, the rest stop in their own places |
| Fog pile-up without Relay, risk advisor on | 8: the advisor can't stop this pile-up by itself; Relay can |

## Why QNX: the evidence

- **Priority inheritance through message passing.** Apps reach Relay through ordinary
  `open`/`read`/`write` on `/dev/relay`. QNX turns each call into a message, and relayd's
  thread serving it runs at the *caller's* priority. A QNX kernel trace of car 1, with
  Maker A's busy thread taking 79% of the CPU, shows relayd serving the safety app at
  priority 30 and Maker A at 12, and never holding the driver up. Switch inheritance off
  with one channel flag (`_NTO_CHF_FIXED_PRIORITY`, `relayd -I`, which also gives relayd a
  low fixed priority of 10) and the same trace shows the request thread stuck at 10,
  waiting up to **400 ms** behind Maker A, with the driver's 100 Hz control loop frozen
  16 times. That's a priority inversion, and the kernel trace proves it
  (`tools/trace_report.py`).
- **Resource managers.** The car's hardware (`/dev/vehicle/*`, `/dev/radio`) and Relay
  (`/dev/relay`) are QNX resource managers. Readers block in the kernel until data
  arrives (deferred replies, `_RESMGR_NOREPLY` + `MsgReply`), with no polling. Swap the
  simulator for real lidar and radio drivers presenting the same devices, and nothing
  above changes.
- **QNX abilities decide who may send a safety message.** relayd creates the custom
  ability `relay/safety` (`procmgr_ability_create`) and checks it in the kernel
  (`iofunc_client_info_able`). Car-maker apps run as an ordinary user and are refused,
  so no maker's app can jump the safety queue or fake a crash warning from inside a car.
- **Microkernel fault isolation, tested by crashing everything.** On every car, 0.6 s
  before the danger, `relay_chaos` makes a car maker's app go wrong in six ways at once:
  - it spins at the highest priority it can get
  - it grabs the steering
  - it crashes
  - it eats memory
  - it pokes at relayd's memory
  - it floods the radio

  relayd is then killed, and crashed with SIGSEGV. This test found four holes, each of which
  crashed cars:
  - QNX lets ordinary users run at priority 63, above the driver.
  - The car's controls were writable by any user.
  - The radio had no rate limit for ordinary messages.
  - A crashed relayd stayed half-dead for 7.7 s. One of its threads sat below the app's
    priority and couldn't run to its end, and the driver waited on it the whole time.

  The fixes are a kernel boot option (`procnto -P 21`), device permissions, a per-car rate
  limit, every relayd thread above the apps, and a kernel timeout in `librelay`. Now the
  same test gives 1 crash, the same as no faults. The faulty app gets
  priority 20, is refused the controls, relayd's memory and the raw radio, and is capped at
  64 MB. relayd is back within milliseconds and apps reconnect by themselves.
- **A protocol with a conformance test.** [`docs/relay-protocol.md`](docs/relay-protocol.md)
  defines Relay precisely enough for an independent implementation. `fleet/conformance.sh`
  checks it on two QNX-enabled cars with 35 checks, including 3,000 garbage frames. The test found
  7 places where relayd broke its own spec, all now fixed.
- **Determinism you can measure.** Mean decision time about 35 µs per 100 Hz tick,
  no control deadlines missed in normal runs; safety message from app to radio usually
  under 0.1 ms and at most 0.6 ms, also with a busy app on every car.

## How it fits together

```
 one QNX 8.0 car (QEMU aarch64 virtual machine, 1 CPU)
 ┌──────────────────────────────────────────────────────────────────────────┐
 │ driver + ChainBreak + decision layer (prio 30)  ──MsgSend──▶ advisor (12) │
 │        │ librelay          maker_a (Maker A's app, prio 12/20) │ librelay   │
 │        ▼                                  ▼                              │
 │ relayd  /dev/relay   rx 45 · sensing 25 · queue 15 · requests at caller's │
 │        │ /dev/radio, /dev/vehicle/*        ▲ relay_guard restarts it      │
 │ carlink (the car's "hardware" as QNX devices)                            │
 └────────┼─────────────────────────────────────────────────────────────────┘
          │ UDP (sim/wire.py = car/include/sim_wire.h)
 ┌────────▼───────────────────────────────────┐      ┌──────────────────────┐
 │ world simulator on the host (sim/world.py) │ ───▶ │ replay page (viz/)   │
 │ physics · lidar in fog · shared radio      │      │ top-down, side by side│
 └────────────────────────────────────────────┘      └──────────────────────┘
```

All driving decisions are made on the QNX-enabled cars. The host only plays the world, and the
cars never receive their true positions.

## Try it

### The demo: one drive

Twelve QNX-enabled cars on one foggy road, 32 seconds, everything Relay does in one run
([sim/scenarios/journey.json](sim/scenarios/journey.json)):

- **Overtaking in fog.** Coming the other way, two cars stuck behind a slow car want to
  pass. With Relay they ask the oncoming lane first, get "I'm in that lane" and wait.
  Without it, one pulls out and meets an oncoming car head-on.
- **A convoy and a private group.** A slow truck asks the cars behind to FOLLOW ME (each
  car's decision layer says no: too fast for what its lidar sees), to KEEP DISTANCE 30 m
  (yes) and to STOP with it (yes). The truck and two cars share a group code and exchange a
  private order; a stranger car between them passes it on and cannot read it.
- **A pothole under water.** The first car's wheel finds it; the cars behind slow to
  30 km/h for it.
- **A broken-down car hidden in fog** blocks the inner lane and says so by radio; the cars
  move into the busy outer lane.
- **The all clear.** A cow stands in the westbound lane. The first car to see it stops and
  warns the cars behind; when the cow walks off, that car says all clear and the cars it
  warned drive on.
- **QNX under load.** Three cars run a car maker's app that keeps the processor busy 400 ms
  of every 500 ms, and at 9 s every fault is injected on one car (relayd killed and
  crashed, an app asking for priority 63, memory and message floods).

Measured on the 12 QNX-enabled cars, three runs of this exact setup on 10 December 2026:
**without Relay 10 of 12 cars crash** every time (a head-on collision and the pile-up
behind it, and the convoy running into the truck when it stops) and 2 hit the pothole at
52 km/h; **with Relay none crash** and only the first car hits the pothole hard. In every
run with Relay the cars behind the cow drove on after its all clear, and relayd on the car
with every fault came back in 4-5 ms after being killed and 14 ms after crashing.

### Watch the recording (no QNX needed, 1 minute)

```bash
./demo.sh replay        # then open the printed URL
```

`viz/demos.html` also lists each feature on its own; `./demo.sh replay-fog` (or `breakdown`,
`crash`, `merge`, `overtake`, `queue`, `pothole`, `convoy`, `busy`, `everything`, `private`)
opens one directly.

The bundled recordings replay top-down (without Relay above, with Relay below, synced in time)
and in 3D (`viz/3d.html`, the "3D view" link): a chase camera, the driver's seat or an
overview, with fog limited to what each car's lidar can see and Relay's warnings glowing
through it. The 3D view says, for the car you follow, whether it is braking for something
it can see or for danger hidden in the fog that Relay warned it about. It also shows the
moves: turn signals while a car waits for a gap and changes lane, the swerve onto the hard
shoulder, oncoming traffic with its headlights in the fog, Relay's "please make me a gap"
messages and the answers (blue rings), and which cars were told to slow down or not to
overtake. In the overtaking recordings (`./demo.sh replay-overtake`) you see a car pull out
into the oncoming lane and meet headlights in the fog, and, with Relay, the oncoming cars
answering "I'm in that lane" while the driver waits. In the pothole recordings
(`./demo.sh replay-pothole`) the first car's wheel finds a pothole hidden under water and
every car behind slows to 30 km/h for it.

### Run it on QNX

**Built and tested with:** QNX SDP 8.0 (QNX OS 8.0.0, QNX Everywhere licence) ·
target: QEMU `virt` machine, aarch64le, image from `mkqnximage --type=qemu` ·
toolchain: `qcc -Vgcc_ntoaarch64le` (GCC 12.2) from the SDP, run in a Linux container ·
host: macOS on Apple Silicon (Apple Hypervisor with a patched QEMU 11.2.0-rc2), or any host
with stock QEMU in software emulation (`FLEET_ACCEL=tcg`, fewer cars).

One-time setup (about an hour, mostly downloads). Full walkthrough with explanations:
[docs/codelab-qnx-fleet-on-apple-silicon.md](docs/codelab-qnx-fleet-on-apple-silicon.md).

```bash
./env/qnx-env.sh build      # container with the SDP host tools
./env/install-sdp.sh        # your myQNX login; installs SDP 8.0 into ../qnx800
./env/install-pkgs.sh       # QEMU target packages
./env/make-image.sh         # the QNX image every car boots
./env/build-qemu.sh         # Apple Silicon only: patched QEMU (GPL-2.0 patch)
```

Then:

```bash
./demo.sh                   # the drive: 12 cars, without vs with Relay, then the replay
./demo.sh busy              # busy cars: QNX as designed vs inheritance off, with kernel traces
./fleet/experiments.sh      # every experiment, 3 seeds each -> runs/results.md
```

Building by hand: `./env/qnx-env.sh run 'source ~/qnx800/qnxsdp-env.sh && make -C ~/qnxprojects/relay/car'`
produces `car/build/aarch64le/{carlink,relayd,relay_guard,driver,maker_a,relay_selftest,relay_spoof,librelay.a}`.
On a car: `/tmp/relay/relay_selftest -r` tests the library, including restart.

## Evidence of QNX use

| Where | QNX feature |
|---|---|
| `car/src/relayd.c`: `main`, `io_read`, `io_write`, `io_devctl`, `io_unblock` | Resource manager at `/dev/relay` (`resmgr_attach`, `iofunc_*`, custom OCB per app), deferred replies, unblock handling, `devctl` commands |
| `car/src/relayd.c`: `main` (`ChannelCreate`, `dispatch_create_channel`) | Channel flags; `_NTO_CHF_FIXED_PRIORITY` only for the inversion experiment |
| `car/src/relayd.c`: `rx_thread`, `sense_thread`, `tx_thread`, `start_thread` | `SCHED_FIFO` priorities chosen per job; pulses (`pulse_attach`, `MsgSendPulse`) to wake the request thread |
| `car/src/carlink.c` | Four resource managers (`/dev/vehicle/sense`, `lidar`, `control`, `/dev/radio`), blocked reads answered on new data |
| `car/src/librelay.c`: `relay_recv`, `relay_send` | `TimerTimeout` kernel timeouts on message passing (no polling); send phase capped at 20 ms so an app never waits on a stuck or dying relayd |
| `car/src/relayd.c`: `main` (`pthread_sigmask`, thread priorities) | Every relayd thread above the apps' band; signals taken only by its high-priority threads |
| `car/src/relay_guard.c` | Process supervision and restart (`posix_spawn`, `waitpid`); `RLIMIT_CORE` 0 so a crashed relayd is gone at once instead of frozen while `dumper` writes 8 MB |
| `env/set-app-priority-ceiling.sh` | Boot image rebuilt with `procnto -P 21` (`mkifs`): ordinary users capped at priority 20, below every safety program |
| `car/src/carlink.c` (`iofunc_attr_init` modes) | Car controls and raw radio root only (`0200`, `0600`) |
| `car/src/relay_chaos.c` | Fault-isolation test: `/proc/PID/as`, signals, `setrlimit`, priorities, all as an ordinary user |
| `car/src/advisor.c`, `car/src/decide.c` (`advisor_ask`) | Risk advisor as its own process: `name_attach` / `name_open`, `MsgSend` with a 2 ms `TimerTimeout`, priority 12 inheriting the driver's 30 while it answers; `advisor -I` turns inheritance off for the experiment |
| `car/src/relay_cert.c`, `car/include/relay_cert.h`, `fleet/make-certs.py` | Per-vehicle ECDSA P-256 keys, certificates and revocation (`relayd -c`) |
| `car/src/relay_conformance.c`, `fleet/conformance.sh` | Protocol conformance test on two cars (raw `/dev/radio` tester) |
| `car/src/relayd.c`: `make_tag`, `rx_thread` | Message signing with the SDP's OpenSSL 3 `libcrypto`; signed send time, replays dropped |
| `car/src/relayd.c`: `main`, `may_send_safety` | QNX custom ability `relay/safety` (`procmgr_ability_create`, `iofunc_client_info_able`) |
| `car/run_car.sh` (`on -u qnxuser ./maker_a`) | Car-maker app run as an ordinary user, without the safety ability |
| `car/run_car.sh` | `waitfor`, `slay`, `tracelogger` on the target |
| `tools/trace_report.py`, `fleet/run.sh` | QNX kernel traces (`tracelogger` → host `traceprinter`) analysed for priorities, waits and inversions |
| `env/make-image.sh`, `env/qnx-env.sh`, `car/Makefile` | `mkqnximage`, `qcc -Vgcc_ntoaarch64le`, SDP 8.0 |
| `env/qemu-hvf-qnx.patch`, `env/build-qemu.sh` | Making the QNX 8.0 QEMU image boot under Apple's Hypervisor |

## Repository

- `car/`: everything that runs on a QNX-enabled car. In `src/`: `relayd.c` (Relay), `librelay.c`
  (the library apps use), `carlink.c` (hardware as devices), `driver.c` (driving),
  `chainbreak.c` (the safety app), `manoeuvre.c` (lane changes, overtaking, requests to the
  cars behind), `decide.c` (decision layer: rules, and the client for the advisor),
  `advisor.c` (the risk advisor, a small neural network as its own process),
  `relay_group.c` (private groups: pairing, convoys, radar; part of librelay),
  `convoy.c` (example private-group app, with the library's self-test),
  `maker_a.c` (example car-maker app), `relay_guard.c` (restart), `relay_selftest.c`,
  `relay_spoof.c` (security tests: forge, record, replay, tamper, lie, fake accept),
  `relay_chaos.c` (crash everything), `relay_conformance.c` (protocol conformance).
  Headers in `include/`: `relay_api.h` (app API), `relay.h` (envelope), `relay_types.h`
  (registry), `chainbreak.h`, `driving.h`, `carlink.h` (devices, shared lidar helper).
- `docs/relay-protocol.md`: the protocol: frame, checks, message types, the manoeuvre
  exchange, what an attacker can and can't do.
- `sim/`: world simulator and scenarios (standard-library Python).
- `fleet/`: run N QNX-enabled cars (`fleet.sh`), run a scenario (`run.sh`), all experiments (`experiments.sh`).
- `viz/`: replay pages, top-down (`index.html`) and 3D (`3d.html`, plain WebGL 2), no
  libraries; `demos.html` lists the eleven demos; sample recordings. `viz/video/`: the three
  videos as code (scenes, diagrams, real terminal captures, narration scripts).
- `tools/`: kernel-trace report, run summaries, the advisor's training data
  (`advisor_data.sh`) and training (`train_advisor.py`, standard-library Python), and the
  video renderer (`make_video.mjs`, `split_voice.mjs`; see [docs/video-shots.md](docs/video-shots.md)).
- `env/`: SDP container, image build, QEMU build.
- `codelab/safety-bus/`: the code for the second codelab (a 120-line version of relayd).
- `codelab/relay-app/`: the code for the third codelab (`ask`: requests and grouped answers).
- `docs/`: [developer guide for car makers](docs/relay-developer-guide.md),
  [results](docs/results.md), codelabs ([a safety service on QNX](docs/codelab-safety-service-on-qnx.md),
  [a QNX fleet on Apple Silicon](docs/codelab-qnx-fleet-on-apple-silicon.md),
  [a car-to-car app on Relay](docs/codelab-car-to-car-app-on-relay.md)),
  day-by-day build notes.

## Limits, plainly

- The world is simulated: 2D road, simulated lidar (72 beams), simulated radio (range,
  delay, loss, one shared 6 Mbit/s channel). The QNX software is real.
- Lidar-based ordering assumes one lane of traffic, needs the car ahead to be visible
  through the fog, and needs gaps that are not all identical.
- Two ways to authenticate messages. Shared-key mode (`relayd -k`, used for the recorded
  results): one fleet key and HMAC-SHA256, so a car whose key is stolen could make fakes.
  Certificate mode (`relayd -c`): each car has its own ECDSA P-256 key and a certificate
  from a fleet authority; made-up certificates, stolen ids and revoked cars are dropped
  (measured, see [docs/relay-protocol.md](docs/relay-protocol.md)). It follows the approach of
  IEEE 1609.2 but is not that standard: own certificate format, no pseudonym certificates,
  and the revocation list is a file, not distributed on the air. The
  sense check limits what a lying car can do but can't see through fog or past the liar.
- Replay protection needs the cars' clocks to agree within about a second. Here they use
  the simulator's clock; a real car would use its radio's synchronised time.
- Private groups rest on a shared code, which must be long and random; a member that
  leaves still holds the keys, so removing one means a new group with a new code.
- The risk advisor is a 5-8-1 network trained only on simulated runs. It adds caution and
  flags most crashes about 2.5 s ahead, but it doesn't reduce crashes in our scenarios.
- Relay is the in-car layer; it is not an implementation of the ETSI or SAE
  vehicle-to-vehicle message standards or of AIS-230. Each Relay message does the job of a
  standard one (BEACON as CAM or BSM, HAZARD as DENM, its all clear as a DENM
  cancellation); the table is in [docs/relay-protocol.md](docs/relay-protocol.md#how-relay-maps-to-the-v2x-standards),
  with what is not done yet: the standard encodings, a sending limit that follows how
  busy the channel is (ETSI DCC), and sending to an area on the map.

## Contact

GelidGeorge. Questions and bug reports: open an issue on this repository, or write to
<removed+github-qnx@gmail.com>.

## License

Apache-2.0 ([LICENSE](LICENSE)), except `env/qemu-hvf-qnx.patch`, which modifies QEMU
and is GPL-2.0 ([env/QEMU-PATCH-LICENSE.md](env/QEMU-PATCH-LICENSE.md)). QNX SDP files
are not included; install them with your own QNX Everywhere licence.
