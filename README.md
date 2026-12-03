# Relay: an open car-to-car communication layer for QNX

**Relay** is a vehicle-to-vehicle message layer that runs on QNX 8.0. Any car maker can
build on it: their apps exchange messages with nearby cars through `/dev/relay`. Relay
passes them on from car to car, works out where each sender is from lidar instead of GPS,
signs them, and guarantees that **no app, however busy or broken, can delay a safety
warning**.

**ChainBreak** is the safety app built on it. In dense fog, the car that sees a stalled
truck warns every car behind it within milliseconds, and each car brakes to its own slot
in the queue.

Every car in the demo is a real QNX 8.0 computer (a QEMU virtual machine) running our C
code. Up to 8 run at once on one Mac. A simulator on the host plays the physical world:
road, lidar in fog, and the radio between cars.

> Video (under 3 minutes): *link added at submission*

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

## Results (8 QNX cars, dense fog, stalled truck, 80 km/h, gaps of 15–21 m)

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
| Same busy cars, but one QNX setting changed: priority inheritance off | 2, control loops frozen up to 400 ms, 78% of control deadlines missed |
| Same busy cars, but no urgency levels: safety waits behind bulk data | **4–5**: warnings stuck up to 4 s behind map tiles |
| Relay killed on a car just before the danger | 1: restarted at once, apps reconnect in ~11 ms |
| A hacked car forges warnings on a clear road, no signing | 0 crashes, but 5–7 cars brake hard and 1–3 swerve onto the shoulder for nothing |
| Same, with Relay's message signing | 0 cars react; all 399 forgeries dropped |
| A hacked car replays a genuine recorded warning, no signing | 0 crashes, but 4 cars brake hard for nothing |
| Same, with signing (signed send time) | 0 cars react; all 397 replayed copies dropped as too old |
| A hacked car changes messages on the way, keeping genuine signatures | 1 (no effect); hop tags drop all 764 changed copies |
| A hacked car **that holds the key** lies about a stopped object | 0 crashes; cars that can see the spot drop the lie (4 cars stop for nothing instead of 5) |
| Radio jammed: half / 90% / all messages lost | 1 / 2–5 / 8: never worse than no Relay |
| **Lane 0 blocked ahead, lane 1 busy, an old car without Relay behind**, no manoeuvres | 2: the old car hits the cars queued in lane 0 |
| Same, with the **manoeuvre protocol** (request, accept, reject; move only when the own lidar sees the gap) | **1**: both cars merge out; only the old car crashes, into the wreck |
| Same, a hacked car sends fake "I'm making room" answers, cars that trust them | 3: a side collision |
| Same fake answers, our rule | **1**: no effect |

## Why QNX: the evidence

- **Priority inheritance through message passing.** Apps reach Relay through ordinary
  `open`/`read`/`write` on `/dev/relay`. QNX turns each call into a message, and relayd's
  thread serving it runs at the *caller's* priority. A QNX kernel trace of car 1, with
  Maker A's busy thread taking 77% of the CPU, shows relayd serving the safety app at
  priority 30 (its own priority is 10) and never holding the driver up. Switch
  inheritance off with one channel flag (`_NTO_CHF_FIXED_PRIORITY`, `relayd -I`) and the
  same trace shows the request thread stuck at priority 10, waiting up to **400 ms**
  behind Maker A, with the driver's 100 Hz control loop frozen 15 times. That's a priority inversion, and the kernel trace proves it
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
- **Microkernel fault isolation.** Every component is its own process. Kill relayd and
  `relay_guard` restarts it immediately; apps using `librelay` reconnect on their next
  call. The car keeps driving throughout. If relayd keeps dying right after starting, the
  guard backs off (10 ms doubling to 1 s) rather than restart-looping at high priority and
  starving the car.
- **Determinism you can measure.** Mean decision time about 35 µs per 100 Hz tick,
  no control deadlines missed in normal runs; safety message from app to radio usually
  under 0.1 ms and at most 0.6 ms, also with a busy app on every car.

## How it fits together

```
 one QNX 8.0 car (QEMU aarch64 virtual machine, 1 CPU)
 ┌──────────────────────────────────────────────────────────────────────────┐
 │ driver + ChainBreak (prio 30)     maker_a (Maker A's app, prio 12/20)    │
 │        │ librelay                         │ librelay                     │
 │        ▼                                  ▼                              │
 │ relayd  /dev/relay   rx 45 · sensing 25 · queue 15 · requests at caller's │
 │        │ /dev/radio, /dev/vehicle/*        ▲ relay_guard restarts it      │
 │ carlink (the car's "hardware" as QNX devices)                            │
 └────────┼─────────────────────────────────────────────────────────────────┘
          │ UDP (sim/wire.py = car/include/relay_wire.h)
 ┌────────▼───────────────────────────────────┐      ┌──────────────────────┐
 │ world simulator on the host (sim/world.py) │ ───▶ │ replay page (viz/)   │
 │ physics · lidar in fog · shared radio      │      │ top-down, side by side│
 └────────────────────────────────────────────┘      └──────────────────────┘
```

All driving decisions are made on the QNX cars. The host only plays the world, and the
cars never receive their true positions.

## Try it

### Just watch (no QNX needed, 1 minute)

```bash
./demo.sh replay        # then open the printed URL
```

The bundled recordings replay top-down: without Relay above, with Relay below, synced in time.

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
./demo.sh                   # 8 cars in fog, without vs with Relay, then the replay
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
| `car/src/librelay.c`: `relay_recv` | `TimerTimeout` kernel timeouts on message passing (no polling) |
| `car/src/relay_guard.c` | Process supervision and restart (`posix_spawn`, `waitpid`) |
| `car/src/relayd.c`: `make_tag`, `rx_thread` | Message signing with the SDP's OpenSSL 3 `libcrypto`; signed send time, replays dropped |
| `car/src/relayd.c`: `main`, `may_send_safety` | QNX custom ability `relay/safety` (`procmgr_ability_create`, `iofunc_client_info_able`) |
| `car/run_car.sh` (`on -u qnxuser ./maker_a`) | Car-maker app run as an ordinary user, without the safety ability |
| `car/run_car.sh` | `waitfor`, `slay`, `tracelogger` on the target |
| `tools/trace_report.py`, `fleet/run.sh` | QNX kernel traces (`tracelogger` → host `traceprinter`) analysed for priorities, waits and inversions |
| `env/make-image.sh`, `env/qnx-env.sh`, `car/Makefile` | `mkqnximage`, `qcc -Vgcc_ntoaarch64le`, SDP 8.0 |
| `env/qemu-hvf-qnx.patch`, `env/build-qemu.sh` | Making the QNX 8.0 QEMU image boot under Apple's Hypervisor |

## Repository

- `car/`: everything that runs on a QNX car. In `src/`: `relayd.c` (Relay), `librelay.c`
  (the library apps use), `carlink.c` (hardware as devices), `driver.c` (driving),
  `chainbreak.c` (the safety app), `manoeuvre.c` (lane changes with help from other cars),
  `maker_a.c` (example car-maker app), `relay_guard.c` (restart), `relay_selftest.c`,
  `relay_spoof.c` (security tests: forge, record, replay, tamper, lie, fake accept).
  Headers in `include/`: `relay_api.h` (app API), `relay.h` (envelope), `relay_types.h`
  (registry), `chainbreak.h`, `driving.h`, `carlink.h` (devices, shared lidar helper).
- `docs/relay-protocol.md`: the protocol: frame, checks, message types, the manoeuvre
  exchange, what an attacker can and can't do.
- `sim/`: world simulator and scenarios (standard-library Python).
- `fleet/`: run N QNX cars (`fleet.sh`), run a scenario (`run.sh`), all experiments (`experiments.sh`).
- `viz/`: replay page (one HTML file, no libraries) and sample recordings.
- `tools/`: kernel-trace report, run summaries.
- `env/`: SDP container, image build, QEMU build.
- `docs/`: [developer guide for car makers](docs/relay-developer-guide.md),
  [results](docs/results.md), [codelab](docs/codelab-qnx-fleet-on-apple-silicon.md),
  day-by-day build notes.

## Limits, plainly

- The world is simulated: 2D road, simulated lidar (72 beams), simulated radio (range,
  delay, loss, one shared 6 Mbit/s channel). The QNX software is real.
- Lidar-based ordering assumes one lane of traffic, needs the car ahead to be visible
  through the fog, and needs gaps that are not all identical.
- Signing uses a shared fleet key (HMAC-SHA256): a car whose key is stolen could sign
  fakes. Production would use per-vehicle certificates (IEEE 1609.2) and revocation. The
  sense check limits what a lying car can do but can't see through fog or past the liar.
- Replay protection needs the cars' clocks to agree within about a second. Here they use
  the simulator's clock; a real car would use its radio's synchronised time.
- Relay is the in-car layer; it is not an implementation of the ETSI or SAE
  vehicle-to-vehicle message standards or of AIS-230.

## License

Apache-2.0 ([LICENSE](LICENSE)), except `env/qemu-hvf-qnx.patch`, which modifies QEMU
and is GPL-2.0 ([env/QEMU-PATCH-LICENSE.md](env/QEMU-PATCH-LICENSE.md)). QNX SDP files
are not included; install them with your own QNX Everywhere licence.
