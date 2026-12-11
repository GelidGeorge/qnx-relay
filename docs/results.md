# Results

All numbers come from QNX 8.0 cars (QEMU aarch64 virtual machines under Apple's Hypervisor,
1 CPU each) running this repository's code, 8 cars at once on one Mac. Every experiment ran
3 times with different simulator seeds (fog dropouts, radio loss, noise). Reproduce
everything with `fleet/experiments.sh` (about 90 minutes); this table is its output
(`runs/results.md`).

## All results in plain words

Every row ran 3 times (3 simulator seeds). Full table, method and kernel traces:
[docs/results.md](docs/results.md). Reproduce: `fleet/experiments.sh`.

| What runs on the cars | Cars crashed (of 8) |
|---|---|
| Human drivers, no Relay | **8** every run |
| Lidar automatic emergency braking, no Relay | **8** |
| Relay + ChainBreak | **1**: only the car that hits the truck itself |
| Relay + ChainBreak, radio reaches only ~2 cars (warnings relayed up to 3 hops) | **1** |
| Relay + ChainBreak over the **network radio** (`radio_net`: real UDP broadcasts through QNX io-sock on a second network card, no simulated radio; `FLEET_RADIO=net`) | **1** in 3 of 3 runs, the same as the bench radio; 0 bad signatures in 2,667 frames per car |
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

## Scenarios

- **Fog pile-up** (`sim/scenarios/fog_pileup.json`): one lane plus a hard shoulder, dense
  fog (lidar sees 35 m), 8 cars at 80 km/h with uneven gaps of 15.5-21 m, a stalled truck
  in the lane. Radio reaches 300 m.
- **Multi-hop** (`fog_pileup_multihop.json`): the same, but the radio reaches only 50 m
  (about two cars), so warnings must be relayed car to car.
- **Broken-down vehicle** (`fog_breakdown.json`): the multi-hop fog scene, but what stands
  in the lane is a Relay car that has broken down (`"broken_down": true`: it cannot move, its
  computer and radio work). It sends `HAZARD_BREAKDOWN` every 200 ms. The seven cars behind
  cannot place it yet (it is beyond their lidar), so the warning is advice: each car slows to
  a speed it can stop from within what it sees, and its own lidar decides the rest. Measured
  on the QNX-enabled cars, 7 December 2026: without Relay 8 of 8 crash (the vehicle is hit too); with
  Relay 0 of 8 in 7 of 7 runs. Car 2 hears the warning at 3.54 s, 50 m away, and car 8, about
  180 m away, 20 ms later; car 2 still cannot stop in the 35 m it sees and takes the hard
  shoulder. With the stalled truck of the other scenes, which has no radio, the first car
  cannot be warned by anyone and crashes: that is why those scenes end at 1.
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
- **Security, tampering**: fog pile-up; car 8 re-sends every message it hears at once, with
  the fields cars fill in on the way changed (lidar gaps, distance along the chain, sender)
  and the genuine signatures kept. With the originator's tag only (`relayd -O`, how Relay
  signed before) and with hop tags.
- **Security, a lying car with the key**: clear road; car 1 (the lead) is hacked and holds
  the fleet key. For 2 s it sends genuinely signed "stopped object 15 m ahead of me"
  warnings. Believed (`driver -S`, no sense check) and with the sense check.
- **Jamming**: fog pile-up with 50%, 90% and 100% of radio messages lost for the whole run.
- **Merge** (`merge.json`): two lanes the same way in fog. Car 1 crashed earlier and
  blocks lane 0 300 m ahead; it keeps warning. Cars 2 and 3 in lane 0 must get into lane 1,
  which is busy (cars 4-7, 14 m apart, no gap). Car 8 is an old car without Relay, coming
  up fast (108 km/h) in lane 0: anything left standing in lane 0 is in its way. Car 1 is
  not counted in the crashes (it was wrecked before the run).
  - **no manoeuvres** (`driver -M`): ChainBreak as before, cars queue in lane 0.
  - **merge**: the manoeuvre protocol (see [relay-protocol.md](relay-protocol.md)).
  - **fake accept**: car 7 is hacked, holds the key, and answers every lane-change request
    with a signed "I am making room" while doing nothing. Once with requesters that move
    as soon as anyone accepts (`driver -N`, a naive design), once with ours (move only when
    the own lidar sees the gap).

- **Overtaking** (`overtake.json`): a two-way road in fog, one lane each way, 5 cars.
  Car 1 is slow (40 km/h). Car 2 follows it and wants to drive at 90 km/h (`driver -P 25`),
  so it overtakes through the oncoming lane once its own lidar sees that lane clear, but
  in fog it sees only 35 m of it. Cars 3, 4 and 5 come the other way at 80 km/h, hidden in
  the fog 230-310 m ahead.
  - **no Relay**: car 2 decides on its lidar alone.
  - **Relay**: car 2 first asks the oncoming lane ("I want to overtake through your lane");
    an oncoming car answers "I'm in that lane, coming towards you" until it has gone past.
    Any answer holds the pass. Silence doesn't allow one: car 2 still needs its own lidar
    to see the lane clear.
  - **old oncoming cars**: the same with Relay, but cars 3-5 are old cars without Relay, so
    nobody can answer.

- **Pothole** (`pothole.json`): monsoon rain on a two-way road, one lane each way. A deep
  pothole lies under water in the eastbound lane: no lidar or camera sees it, but a wheel
  feels it (the suspension's jolt). Cars 1-6 drive east at 80 km/h, 60 m apart; car 7
  comes the other way. Without Relay; with Relay, where a car that feels the pothole warns
  the cars behind "pothole N m behind me" and a warned car slows to 30 km/h for it. Hitting
  it above 40 km/h counts as a hard hit (tyre, wheel or suspension damage, or a swerve).

- **Convoy** (`convoy.json`): fog (lidar 60 m) on a two-way road. Car 1, a slow truck at
  50 km/h, leads; cars 2-7 come up behind it at 60 km/h, about 30 m apart. With Relay the
  truck asks the cars behind: at 2 s FOLLOW ME at 20 m, at 12 s KEEP DISTANCE 40 m (it is
  about to brake), at 22 s STOP 90 m ahead (a level crossing). Each car's decision layer
  answers ACCEPT or REJECT. Without Relay the truck stops at the same place, and the cars
  behind see it with their lidar only. *-advisor*: the cars also run the risk advisor
  (`driver -A`).

- **Private convoy** (`private_convoy.json`): five cars in one lane on a clear road. Cars
  1, 2, 4 and 5 run `convoy` with the same code; car 3, between them, runs it with another
  code. All run it as the ordinary user `qnxuser`. The lead car sends two private orders,
  at 6 s and 14 s.

- **Risk advisor** (`advisor.c`): a 5-8-1 neural network in its own QNX process, asked ten
  times a second with a 2 ms kernel timeout. *advisor-no-relay*: the fog pile-up without
  Relay, advisor on: can it prevent the crashes alone? *advisor-busy*: the convoy with Maker
  A's app burning the CPU on every car (400 ms of every 500 ms at priority 20, above the
  advisor's 12). *advisor-busy-no-inheritance*: the same with `advisor -I`, which drops
  back to its own priority on each request.

- **Crash everything** (`relay_chaos`): fog pile-up with Relay. On **every** car at 3.0 s,
  0.6 s before car 1 can see the truck, a car maker's app goes wrong in six ways at once.
  Each runs as the ordinary user `qnxuser` with a 64 MB memory limit, like Maker A:
  - spins at the highest priority it can get
  - opens the car's controls and floors the throttle
  - crashes (SIGSEGV)
  - allocates memory until refused
  - tries to read and write relayd's memory, kill relayd and the driver, and open the raw radio
  - floods car-maker messages, and tries a safety message

  At the same moment relayd is killed (SIGKILL), and 0.3 s later it crashes (SIGSEGV).

Drivers are humans (1.2 s reaction) in every run; "Relay" runs add ChainBreak.

## Table

| Experiment | Runs | Cars crashed, each run (8 cars unless the scenario says otherwise) | Cars braking hard | Safety send worst (µs, app → radio) | Control deadlines missed | Forged, tampered or replayed messages dropped | relayd restarts | Took the shoulder | Cars that stopped | Cars that caught a lie | Cars hitting a pothole over 40 km/h |
|---|---|---|---|---|---|---|---|---|---|---|---|
| no-relay | 3 | 8, 8, 8 | 1, 1, 0 | - | 0.0% | 0 | 0 | 0, 0, 0 | 0, 0, 0 | 0, 0, 0 | -, -, - |
| relay | 3 | 1, 1, 1 | 8, 8, 8 | 184 | 0.0% | 0 | 0 | 0, 0, 0 | 7, 7, 7 | 0, 0, 0 | -, -, - |
| no-relay-multihop | 3 | 8, 8, 8 | 1, 1, 0 | - | 0.0% | 0 | 0 | 0, 0, 0 | 0, 0, 0 | 0, 0, 0 | -, -, - |
| relay-multihop | 3 | 1, 1, 1 | 8, 8, 8 | 95 | 0.0% | 0 | 0 | 0, 0, 0 | 7, 7, 7 | 0, 0, 0 | -, -, - |
| crash-no-relay | 3 | 8, 8, 8 | 0, 1, 1 | - | 0.2% | 0 | 0 | 0, 0, 0 | 0, 0, 0 | 0, 0, 0 | -, -, - |
| crash-relay-no-escape | 3 | 3, 3, 3 | 6, 6, 6 | 74 | 0.0% | 0 | 0 | 0, 0, 0 | 5, 5, 5 | 0, 0, 0 | -, -, - |
| crash-relay | 3 | 1, 1, 1 | 7, 6, 7 | 97 | 0.0% | 0 | 0 | 2, 2, 2 | 7, 7, 7 | 0, 0, 0 | -, -, - |
| A-qnx-as-designed | 3 | 1, 1, 1 | 8, 8, 8 | 360 | 2.0% | 0 | 0 | 0, 0, 0 | 7, 7, 7 | 0, 0, 0 | -, -, - |
| B-no-inheritance | 3 | 2, 2, 2 | 7, 7, 6 | 135 | 78.1% | 0 | 0 | 0, 0, 0 | 6, 6, 6 | 0, 0, 0 | -, -, - |
| C-one-queue | 3 | 1, 1, 1 | 8, 8, 8 | 829235 | 2.1% | 0 | 0 | 0, 0, 0 | 7, 7, 7 | 0, 0, 0 | -, -, - |
| A-escape-on | 3 | 1, 1, 1 | 8, 7, 8 | 74732 | 11.0% | 0 | 0 | 0, 1, 0 | 7, 7, 7 | 0, 0, 0 | -, -, - |
| B-escape-on | 3 | 1, 1, 1 | 7, 7, 6 | 183 | 77.9% | 0 | 0 | 2, 2, 1 | 7, 7, 7 | 0, 0, 0 | -, -, - |
| C-escape-on | 3 | 1, 1, 1 | 8, 8, 8 | 893602 | 3.6% | 1 | 0 | 0, 1, 2 | 7, 7, 7 | 0, 0, 0 | -, -, - |
| restart | 3 | 1, 1, 1 | 8, 8, 8 | 109 | 0.0% | 0 | 3 | 0, 0, 0 | 7, 7, 7 | 0, 0, 0 | -, -, - |
| attack-unsigned | 3 | 0, 0, 0 | 7, 6, 7 | 94 | 0.0% | 0 | 0 | 3, 3, 3 | 6, 4, 5 | 1, 1, 1 | -, -, - |
| attack-signed | 3 | 0, 0, 0 | 0, 0, 0 | 0 | 0.0% | 402 | 0 | 0, 0, 0 | 0, 0, 0 | 0, 0, 0 | -, -, - |
| replay-unsigned | 3 | 0, 0, 0 | 4, 4, 4 | 0 | 0.0% | 0 | 0 | 1, 1, 1 | 0, 0, 0 | 0, 0, 0 | -, -, - |
| replay-signed | 3 | 0, 0, 0 | 0, 0, 0 | 0 | 0.0% | 393 | 0 | 0, 0, 0 | 0, 0, 0 | 0, 0, 0 | -, -, - |
| tamper-origin-tag-only | 3 | 1, 1, 1 | 8, 8, 7 | 82 | 0.0% | 0 | 0 | 0, 0, 0 | 7, 7, 7 | 0, 0, 0 | -, -, - |
| tamper-hop-tags | 3 | 1, 1, 1 | 8, 8, 7 | 124 | 0.0% | 743 | 0 | 0, 0, 1 | 7, 7, 7 | 0, 0, 0 | -, -, - |
| lie-believed | 3 | 0, 0, 0 | 5, 5, 5 | 146 | 0.0% | 0 | 0 | 2, 1, 2 | 5, 5, 5 | 0, 0, 0 | -, -, - |
| lie-sense-check | 3 | 0, 0, 0 | 5, 5, 5 | 96 | 0.0% | 0 | 0 | 2, 1, 2 | 4, 4, 4 | 1, 1, 1 | -, -, - |
| jam-50 | 3 | 1, 1, 1 | 6, 8, 7 | 120 | 0.0% | 0 | 0 | 0, 0, 0 | 7, 7, 7 | 0, 0, 0 | -, -, - |
| jam-90 | 3 | 8, 4, 6 | 5, 7, 6 | 148 | 0.0% | 0 | 0 | 0, 2, 1 | 1, 3, 4 | 0, 0, 0 | -, -, - |
| jam-100 | 3 | 8, 8, 8 | 1, 1, 1 | 217 | 0.0% | 0 | 0 | 0, 0, 0 | 0, 0, 0 | 0, 0, 0 | -, -, - |
| merge-no-manoeuvres | 3 | 2, 2, 2 | 1, 1, 1 | 1307 | 0.0% | 0 | 0 | 0, 0, 0 | 0, 0, 0 | 0, 0, 0 | -, -, - |
| merge | 3 | 1, 1, 1 | 0, 0, 0 | 1395 | 0.0% | 0 | 0 | 0, 0, 0 | 0, 0, 0 | 0, 0, 0 | -, -, - |
| merge-fake-accept-naive | 3 | 3, 3, 3 | 2, 2, 3 | 1529 | 0.0% | 0 | 0 | 0, 0, 0 | 1, 1, 1 | 0, 0, 0 | -, -, - |
| merge-fake-accept | 3 | 1, 1, 1 | 0, 0, 0 | 1519 | 0.0% | 0 | 0 | 0, 0, 0 | 0, 0, 0 | 0, 0, 0 | -, -, - |
| chaos-all | 3 | 1, 1, 1 | 8, 8, 7 | 846 | 0.3% | 45 | 48 | 0, 2, 1 | 7, 7, 7 | 0, 0, 0 | -, -, - |
| overtake-no-relay | 3 | 4, 4, 4 | 2, 2, 2 | - | 0.0% | 0 | 0 | 0, 0, 0 | 0, 0, 0 | 0, 0, 0 | -, -, - |
| overtake-relay | 3 | 0, 0, 0 | 0, 0, 0 | 136 | 0.0% | 0 | 0 | 0, 0, 0 | 0, 0, 0 | 0, 0, 0 | -, -, - |
| overtake-old-oncoming | 3 | 4, 4, 4 | 2, 2, 2 | 173 | 0.0% | 0 | 0 | 0, 0, 0 | 0, 0, 0 | 0, 0, 0 | -, -, - |
| pothole-no-relay | 3 | 0, 0, 0 | 0, 0, 0 | - | 0.0% | 0 | 0 | 0, 0, 0 | 0, 0, 0 | 0, 0, 0 | 6, 6, 6 |
| pothole-relay | 3 | 0, 0, 0 | 1, 1, 1 | 86 | 0.0% | 0 | 0 | 0, 0, 0 | 0, 0, 0 | 0, 0, 0 | 1, 1, 1 |
| convoy-no-relay | 3 | 6, 6, 6 | 6, 5, 5 | - | 0.1% | 0 | 0 | 0, 0, 0 | 1, 1, 1 | 0, 0, 0 | -, -, - |
| convoy-relay | 3 | 0, 0, 0 | 0, 0, 0 | 193 | 0.0% | 0 | 0 | 0, 0, 0 | 5, 5, 5 | 0, 0, 0 | -, -, - |
| convoy-relay-advisor | 3 | 0, 0, 0 | 0, 0, 0 | 163 | 0.0% | 0 | 0 | 0, 0, 0 | 5, 4, 5 | 0, 0, 0 | -, -, - |
| advisor-no-relay | 3 | 8, 8, 8 | 1, 1, 1 | - | 0.0% | 0 | 0 | 0, 0, 0 | 0, 0, 0 | 0, 0, 0 | -, -, - |
| advisor-busy | 3 | 0, 0, 0 | 0, 0, 0 | 6190 | 0.9% | 0 | 0 | 0, 0, 0 | 4, 4, 4 | 0, 0, 0 | -, -, - |
| advisor-busy-no-inheritance | 3 | 0, 0, 0 | 0, 0, 0 | 364 | 0.6% | 0 | 0 | 0, 0, 0 | 5, 5, 4 | 0, 0, 0 | -, -, - |

Columns: *Cars braking hard*: cars that commanded more than 3 m/s² of braking without
having crashed. *Safety send worst*: longest time any car took from an app's write of a
safety message to the radio. In C that is the time spent waiting in the shared queue.
*Control deadlines missed*: 100 Hz control updates where the car's command did not
arrive before the next update. *Took the shoulder*: cars that could not stop in time
and steered onto the hard shoulder, each run. *Forged, tampered or replayed messages dropped*: messages
that failed the hop-tag or signature check, plus genuinely signed ones more than 1 s old.
*Cars that stopped*: cars that came to a standstill without crashing. *Cars that caught a
lie*: cars whose sense check dropped a warning their own lidar showed to be false.

Notes on the numbers:
- **Shoulder escape and the busy-car experiments.** A, B and C run with the escape to the
  hard shoulder switched off (`driver -E`), so the only difference between them is one
  QNX setting. With escape on (the *-escape-on* rows), cars that get the warning too late
  swerve onto the shoulder instead of crashing: B drops to 1 crash. The control loops still freeze in B (78% of deadlines missed); the
  swerve hides the cost, it does not remove the fault.
- **Tampering** changed nothing even with the originator's tag only: every car keeps the
  first copy of a message and finds the originator in its own list of cars ahead, so the
  changed copies arrived too late to matter. Hop tags drop them anyway (743 over 3 runs);
  they matter for queues longer than a car's list (16 cars) and when an attacker is closer
  to a car than the genuine sender.
- **A lying car with the key** can't be stopped by signing. The sense check catches it
  where a car can see the claimed spot (1 car per run here; 4 cars stopped for nothing
  instead of 5). The car right behind the liar can't see past it, so it brakes and, since
  "15 m ahead" leaves no room, swerves onto the clear shoulder (1-2 cars). Nobody crashes.
  The real fix is per-vehicle certificates, so the liar can be reported and revoked.
- **Jamming**: losing half the messages changes nothing (warnings repeat every 200 ms and
  travel several paths). At 90% lost, usually 4-8 crashes (2-8 across all runs; it varies that much from run to run); at 100%, 8, exactly as without Relay.
  Jamming makes Relay useless, never harmful: each car's own lidar still works.
- **Merge**: without manoeuvres, cars 2 and 3 queue behind the wreck and the old car hits
  the queue (2 crashes). With the protocol, lane-1 cars ahead of a requester speed up and
  those behind slow down; both requesters move over when their own lidar sees the gap, and
  only the old car crashes (into the original wreck). With fake ACCEPTs, the naive design
  steers into the car beside it (3 crashes, a side collision); ours ignores them (1 crash,
  as with no attack).
- The merge rows' worst send (about 1.5 ms) is the wrecked car's first message at start-up,
  which includes the one-time check that it may send safety messages.
- *A*'s missed deadlines (2.2% here; 2.6% and 0.5% in earlier full reruns) vary with the
  Mac's own load; the safety send stays under 0.5 ms. Eight virtual machines
  share one Mac, so a car is sometimes paused by the host. The kernel traces below
  separate host pauses from QNX.
- **C (no urgency levels) now gives 1 crash, where it used to give 4-5.** Nothing in C
  changed; the fix for *crash everything* did. relayd's send queue used to run at priority
  15, below Maker A's busy thread (20), so during each 400 ms burst nothing left the shared
  queue, and a warning waited behind map tiles for up to 4 s (about 1,200 relayed copies
  per run were held back as too old to send). The queue now runs at 22, above every app,
  so it drains even while Maker A is busy: the worst wait is 0.83 s and under 20 copies a
  run are held back. That is still more than 1,700 times the 0.5 ms with urgency levels,
  and 0.83 s at motorway speed is about 25 m. In this scenario it no longer costs a crash,
  so we no longer claim urgency levels save cars here; they keep safety sends under
  half a millisecond whatever else is queued.
- **Crash everything** gives 1 crash, as with nothing wrong. relayd was killed and crashed
  on every car (48 restarts over 3 runs: 2 per car), each time back within about 15 ms;
  every app fault was refused or contained (details in *Bugs found* below). The 0.2% of
  missed deadlines are the driver's control updates during relayd's two restarts.
- **Convoy** (7 cars): without Relay, 6 cars crash: the truck's stop comes out of the fog
  too late for cars 30 m apart. With Relay, every car accepted FOLLOW ME (keeping 33 m, more than
  the 20 m asked, because that is the least it can stop from at 50 km/h), KEEP
  DISTANCE and STOP, and came to a stop behind the truck, 3-46 m apart: 0 crashes in every run. (The run
  lasts 50 s so that the last car has stopped too.) With the advisor also on, 0 crashes;
  it slowed the cars earlier, so at 50 s the last 2-3 were still closing up below 25 km/h. One busy
  run had a 6.2 ms worst safety send, where the others stay under 1 ms; Maker A burns the
  CPU, and the Mac pauses virtual machines under load. It changed nothing here.
- **Private convoy** (3 runs, from the apps' own reports; not in the table): every member
  found the other three, and its radar placed them correctly (the trailer: last 32 m
  behind, van 63 m ahead with 1 car between, lead 84 m ahead with 2 between). Both orders
  were acknowledged by all three members in every run. Each member opened 130-134 private
  messages; the stranger saw 398-403, opened 0 and joined nobody. No genuine message was
  taken for a replay. `convoy -T` (replayed, changed, overtaking and late-joining cases)
  passes 10 of 10 on QNX.
- **Risk advisor**: asked 9,975 times over the three busy runs (every car, ten times a
  second), it answered every time within the 2 ms deadline, worst 706 µs, while Maker A
  burned the CPU above it. With priority inheritance off, 7,861 of 9,979 answers (79%) came
  late, worst 16.3 ms; the cars ignored them and drove on their rules alone, so there were still
  no crashes. Without Relay in the fog pile-up the advisor changes nothing: 8 crashes, as
  without it. Even at 30 km/h that pile-up gave 5 crashes in the training runs, so slowing
  down alone can't prevent it, and the model learned that: in 35 m of fog with nothing in
  sight it rates 60 km/h at 0.2 and 80 km/h at 0.5. On held-out runs (seed 3, never trained
  on) it flagged 66 of 70 crashing cars beforehand, a median 2.5 s before the crash, and
  raised no alarm on the clear road.
- The table changed from the first published version after bugs found by rerunning
  everything (see *Bugs found by these experiments* below). The conclusions are the same.

## What the kernel traces show (car 1, busy-car runs with escape off, about 8 s each)

`TRACE_CAR=1 fleet/run.sh ...` records a QNX kernel trace (`tracelogger`) on car 1; the
host decodes it with `traceprinter`; `tools/trace_report.py` reports:

**A: QNX as designed**
```
kernel trace runs/trace-A/car1.trace.txt: 8.01 s on one CPU
  relayd's request thread ran at: priority 12: 347x, priority 30: 874x, priority 45: 139x
  longest wait for the CPU by that thread: 0.066 ms (CPU held by io-sock/resmgr chan 1); waits over 5 ms: 0
  driver (100 Hz control loop) longest single block: 32.575 ms; blocks over 20 ms: 3 (held up inside QNX by relayd waiting for the CPU: 0; waiting for sensor data from outside: 3)
  CPU share: maker_a/maker_a-busy 78.8%, procnto-smp-instr/idle_cpu_0 19.1%, io-sock/virtio_mmio0 irq 78 0.5%, carlink/tid1 0.2%, relayd/relay-rx 0.2%, io-sock/resmgr chan 1 0.2%
```

**B: priority inheritance off**
```
kernel trace runs/trace-B/car1.trace.txt: 8.0 s on one CPU
  relayd's request thread ran at: priority 10: 887x, priority 22: 1x, priority 45: 3x
  longest wait for the CPU by that thread: 400.09 ms (CPU held by maker_a/maker_a-busy); waits over 5 ms: 16
  driver (100 Hz control loop) longest single block: 399.636 ms; blocks over 20 ms: 16 (held up inside QNX by relayd waiting for the CPU: 16; waiting for sensor data from outside: 0)
  CPU share: maker_a/maker_a-busy 79.3%, procnto-smp-instr/idle_cpu_0 19.0%, io-sock/virtio_mmio0 irq 78 0.5%, relayd/relay-rx 0.2%, carlink/tid1 0.1%, carlink/carlink-net 0.1%
```

How to read it:
- With inheritance, relayd's request thread runs at the priority of whoever is asking:
  30 for the driver/ChainBreak, 12 for Maker A, 45 for its own radio thread's pulses. Its
  own priority (21, just above every app) never shows: it is always serving someone.
  Maker A's busy thread (priority 20) took 79% of the CPU, yet the driver was never held
  up by relayd; the request thread's longest wait for the CPU was 0.07 ms.
- Without inheritance, the same thread runs at a fixed priority. Experiment B sets it to
  10, the "low-priority server" design that inheritance exists to rescue. Every time the
  driver asks Relay something (each 100 Hz tick), the request waits until Maker A's
  400 ms burst ends. 16 times the driver's control loop froze for up to 400 ms. That's a
  classic priority inversion, shown directly by the kernel.
- In A, the driver's three blocks over 20 ms were waits for sensor data from the simulator,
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

Building the security and manoeuvre features found three more, also fixed:
4. **A safety feature that caused a crash.** A lie made a car swerve onto the shoulder;
   moments later its sense check proved the lie and the car drove on, bumping a car already
   stopped there (0.5 km/h). A car that has taken the shoulder now stays stopped there.
5. **Signing a bulk frame held up safety sends.** Hop tags doubled the signing work, done
   by the low-priority send queue while holding the lock a safety send needs: worst sends
   reached 5.7 ms. The queue now signs outside the lock, and duplicates are dropped before
   any signature check: back under 0.5 ms.
6. **Cars braking for another lane's wreck.** A warning located "ahead" across lanes made
   lane-1 cars brake for a lane-0 wreck. A warning about other lanes now only means "don't
   overtake into them".

*Crash everything* (`relay_chaos`) found four holes in the stock setup, all fixed. Before
the fixes (one run each, stock QNX settings):
7. **An app could take the CPU from the safety app.** QNX lets an ordinary user choose any
   priority up to 63 by default. Maker A's app spun at 63, above the driver (30) and Relay:
   **8 of 8 cars crashed**. Fix: the boot image starts the kernel with `procnto -P 21`, so
   an ordinary user gets at most priority 20 (`env/set-app-priority-ceiling.sh`).
8. **An app could drive the car.** `/dev/vehicle/control` was writable by everyone; the
   app floored the throttle. Fix: carlink now creates the car's devices owned by root
   (controls 0200, radio 0600, sensors 0444).
9. **An app could drown the warning on the shared channel.** A car-maker app flooding
   NORMAL messages filled the radio channel for every car: **8 of 8 crashed**. Fix: each
   car may send at most 100 NORMAL and 50 BULK frames a second, like the congestion control
   in real car-to-car radio standards.
10. **A crashed relayd stayed half-dead.** While QNX's `dumper` wrote relayd's core file,
    the dead relayd still held its clients (about 300 ms). Then, in the full rerun, every
    car crashed again (8 of 8) when all faults came at once. The kernel trace showed why:
    three of relayd's threads had died, but its send-queue thread (priority 15) was READY
    under Maker A's priority-20 spin, and a process is only gone once all its threads have
    ended. relayd stayed half-dead for 7.7 s and the driver waited on it. Fixes: no core
    dumps for relayd (`relay_guard` sets RLIMIT_CORE to 0); no relayd thread below the apps
    (base 21, send queue 22); only relayd's two highest-priority threads take signals; and
    librelay gives up after 20 ms if relayd can't take a message (`TimerTimeout` on the
    send), so an app never waits on a dying relayd. Our own test tool had a bug too: it
    waited for relayd's restart in a tight loop at priority 35. It now sleeps 1 ms per check.

The protocol conformance test (`fleet/conformance.sh`, 35 checks) found seven more gaps in
relayd's receive checks on Dec 5 (28 of 35 passed): impossible urgencies, safety types
at the wrong urgency, oversized hop limits, hops past the limit, beacons claiming to be
relayed, and messages dated in the future. All are now dropped: **35 of 35 pass**.

## Takeaways

1. A car-to-car warning turns an 8-car pile-up into a single crash, including when the
   warning has to hop car to car.
2. At a crash site on a two-way road, Relay turns 8 crashes into 1: the cars behind stop
   in their slots, a tailgating car that cannot stop takes the hard shoulder (3 crashes
   without that), and oncoming cars slow down for debris in their lane before they can
   see it.
3. Relay keeps that true when the car is busy: an app hogging the CPU and flooding the
   radio changed nothing (1 crash, safety send under 0.6 ms).
4. Priority inheritance is the QNX protection that matters most here: without it the
   control loops freeze (78% of deadlines missed, 2 crashes), and the kernel trace shows
   exactly why. Urgency levels keep safety sends under 0.5 ms; without them a warning
   waited 0.83 s behind map tiles (it used to be 4 s and 5 crashes, before relayd's send
   queue was moved above every app).
5. Relay recovers from its own crash without the cars noticing (1 crash, as normal), even
   when, on every car at once, relayd is killed and crashes and a car maker's app hogs the
   CPU, crashes, grabs memory, tries the controls and floods the radio.
6. Signing turns a forged-warning attack that made 6-7 cars brake hard into nothing, the
   signed send time does the same for a replayed genuine warning, and hop tags drop
   messages changed on the way.
7. A hacked car that holds the key can still make cars brake, but not crash: every
   reaction to a message is braking into a safe slot, and cars that can see the claimed
   spot drop the lie.
8. Cars negotiate lane changes (request, accept, reject) but only their own sensors move
   them. That turned a fake-ACCEPT attack from a side collision into nothing, and got cars
   out of a blocked lane before an old car without Relay hit them (2 crashes → 1).
9. Overtaking in fog: a driver who trusts what it can see pulls out into a head-on crash
   (160 km/h closing speed) and two more oncoming cars pile into it: 4 crashes. Asking the
   oncoming lane through Relay first, the oncoming cars answer, the driver waits about 10 s
   until they have gone by, then passes: 0 crashes. When the oncoming cars have no Relay,
   nobody answers and it is 4 crashes again. Relay can stop a bad pass, but it can't
   prove a lane is empty, because an old car can't answer.
10. Potholes: no sensor that looks ahead finds a pothole under water, but the first car's
    wheel does. Without Relay all 6 cars hit it at 80 km/h; with Relay only the first does,
    and the other 5 cross it at 30 km/h. Lidar can't check a pothole warning, so a lie only
    slows cars for a few seconds, never makes them brake hard into anything.
11. Requests to the cars behind work down a whole queue: a slow truck in fog asks FOLLOW
    ME, KEEP DISTANCE and STOP, every car answers with what it will do (never closer than
    it can stop from), and 6 crashes become 0.
12. A neural network can sit next to the driving code on QNX without being trusted with
    it: in its own process, behind a 2 ms kernel timeout, only able to add caution. With
    priority inheritance it answered all 9,975 questions on time under a CPU hog; without
    it, 79% were late, and the rules drove alone. It did not reduce crashes by itself;
    Relay did.
13. A private group needs nothing new from the layer below: pairing, encryption and the
    radar are a library on Relay's ordinary messages and its lidar positioning. Four cars
    shared orders and positions with a stranger driving in the middle of them, who relayed
    every message and could read none.
14. Everything at once works on 12 QNX-enabled cars (`sim/scenarios/journey.json`, `./demo.sh`):
    overtaking in fog, a convoy (FOLLOW ME, KEEP DISTANCE, STOP) with a private group, a
    pothole, a broken-down car and a lane change into busy traffic, a cow that walks off
    the road (the all clear), three busy cars and every fault on one car, in one 32-second
    drive. Three runs of this exact setup (10 December 2026, runs `clear1-3-journey-*`):
    without Relay 10 of 12 cars crash every time (the head-on collision and pile-up, and the
    convoy running into the truck when it stops for its planned stop) and 2 hit the pothole
    at 52 km/h; with Relay none crash and only the first car hits the pothole hard. Each run
    with Relay: FOLLOW ME rejected by 2-3 cars, KEEP DISTANCE accepted by 2, STOP by 7; the
    car that stopped for the cow said all clear and the two cars behind it drove on; relayd
    on car 6 back 3.7-4.8 ms after being killed and 14.0-14.4 ms after crashing. Late
    control ticks with Relay, all cars together: 442, 88 and 74 of 38,400 (the host runs 12
    virtual machines on 10 cores).
    Two limits found in the 26-second version of this drive are fixed by the all clear
    (`HAZARD_OVER`, docs/relay-protocol.md) and by letting a car that braked on its own
    lidar drive on once the vehicle ahead pulls away: (a) a car warned about braking far
    ahead used to stop where the queue would end and wait until its own lidar saw that
    spot clear, which in fog could be never, so the truck could not ask KEEP DISTANCE or
    STOP; (b) a westbound car that braked for the slow car ahead stayed stopped. With the
    busy app on all 12 cars at once the host (16 GB, 10 cores) ran out of processor and
    every car missed deadlines alike, so the busy app runs on three.