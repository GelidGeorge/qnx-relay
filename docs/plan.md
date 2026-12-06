# Plan (updated Dec 2, 2026)

Hackathon: QNX Global Hackathon. Category **Automotive & Mobility**; bonus entries Best
Codelab / Tutorial and Best use of QNX-specific Technologies.
Deadline: Dec 15, 2026, 2:00 pm Eastern = Dec 16, 00:30 India time. Target submit: Dec 14.

**Direction (decided Dec 2):** Relay, the open car-to-car communication layer car makers
build on, is the product. ChainBreak (fog pile-up prevention) is the safety app that
proves it. The "why QNX" proof: a busy car maker's app can never delay a safety warning,
shown with QNX kernel traces. No object detection: it would not show QNX. (Overtaking was
left out too, then added on Dec 6 as a Relay message use: asking the oncoming lane.)

## Done (Dec 1–2)

- [x] Fleet of 8 QNX 8.0 cars on one Mac (Apple Hypervisor, patched QEMU), 12 s boot
- [x] World simulator: physics, lidar in fog, shared radio channel (6 Mbit/s), crashes
- [x] carlink: the car's hardware as QNX resource managers
- [x] Relay (`/dev/relay`): envelope, urgency queues, multi-hop, duplicates, rotating ids,
      GPS-free ordering from lidar gaps, signing (HMAC-SHA256), experiment switches
- [x] librelay (C API, reconnect, kernel timeouts), message registry, developer guide
- [x] ChainBreak (slot stopping), Maker A example app (road reports, CPU hog, map flood)
- [x] relay_guard restart, relay_selftest, relay_spoof security test
- [x] Kernel-trace proof of priority inheritance (`tools/trace_report.py`)
- [x] Replay page, one-command demo, experiment runner, README, codelab, video script

## Done (Dec 3): review fixes

- [x] Safety messages: type/urgency rules enforced; QNX custom ability `relay/safety`
      required (Maker A runs as `qnxuser` and is refused)
- [x] Replay protection: signed send time, signed messages older than 1 s dropped;
      `relay_spoof -w/-p` record and replay test
- [x] Privacy: message counter restarts at a random value on every id change
- [x] Cleanup: one shared lidar helper (`car_lidar_gap`), ChainBreak in its own module
      (`chainbreak.c/.h`), Python stub cars removed, small bugs (bulk rate 0, uninitialised
      sense data)
- [x] Bugs found by rerunning everything, fixed: a car could freeze at the end of a run
      (relayd and carlink retrying a failed read forever at high priority); broadcast storm
      under load (duplicate table overwrote live entries, now 4-way); relay_guard restart
      loop (now backs off); relayed copies that already waited over 1 s are no longer sent
- [x] All experiments rerun on the final code (36 runs, fleet still reachable after)

## Done (Dec 3, ahead of plan): crash site

- [x] Hazard severity (caution / danger / critical) and blocked lanes from the lidar
- [x] Escape to the hard shoulder when a warned car cannot stop in time
- [x] Oncoming traffic: slows for a hazard in its lane whose position is unknown
- [x] "Don't overtake" when a warning blocks another lane
- [x] Simulator: two-way roads, westbound cars, head-on collisions, emergency steering
- [x] Crash-site scenario, replay page for two-way roads, `./demo.sh crash`
- [x] All experiments rerun (busy-car ablations with escape off and on)

## Done (Dec 4): attacks and the manoeuvre protocol

- [x] Hop tags: each transmitting car signs the fields it fills in; beacons count once
- [x] Sense check: a warning the own lidar shows false is dropped, its sender ignored
- [x] Attack tests: tampering, a lying car with the key, fake ACCEPTs; radio jamming
- [x] Manoeuvre protocol: REQUEST / ACCEPT / REJECT (with reasons) / CANCEL / DONE;
      only a car's own sensors move it; merge scenario, `./demo.sh merge`
- [x] `docs/relay-protocol.md`: frame, checks, message types, threat table
- [x] Bugs found and fixed: signing under a lock (5.7 ms safety sends), a shoulder bump
      after a caught lie, cars braking for another lane's wreck
- [x] All 29 experiments rerun (3 seeds each)

## Done (Dec 4–5, ahead of plan): crash everything, conformance, second codelab

- [x] `relay_chaos`: a car maker's app goes wrong six ways on every car at once, and relayd
      is killed and crashes, just before the danger
- [x] It found three holes, each of which crashed cars, now fixed:
  - ordinary users may use priority 63 by QNX default: the boot image now has
    `procnto -P 21`, capping them at 20
  - the car's controls and raw radio were writable by any user: now root only
  - no rate limit on NORMAL messages, so a flood filled the shared channel: now 100/s per car
- [x] relayd's 8 MB core dump froze its clients for ~300 ms: `relay_guard` turns dumps off
- [x] A crashed relayd stayed half-dead for 7.7 s while an app spun at 20: its queue thread
      (priority 15) couldn't run to its end. Every relayd thread is now above the apps
      (base 21, queue 22), only high threads take signals, and librelay times out the send
      phase after 20 ms. Found on the first full rerun (8 of 8 crashed), traced, fixed
- [x] Adaptive partitioning: not in QNX 8.0 (no module in the SDP, no docs), so not claimed
- [x] `relay_conformance` + `fleet/conformance.sh`: 35 checks on two cars, written from the
      spec. It found 7 receive-side gaps in relayd, now fixed. The spec now states tags,
      receive rules and rate limits exactly
- [x] Second codelab: a safety service on QNX (`codelab/safety-bus/`, every step run on QNX)
- [x] All experiments rerun on the fixed system
- [x] 3D replay (`viz/3d.html`): same recordings, chase / driver's seat / overview cameras, lidar-range fog

## Done (Dec 6): overtaking

- [x] Driver `-P SPEED`: follows slower traffic, overtakes through the oncoming lane when
      its own lidar sees it clear (dead-reckons the passed car through fog dropouts)
- [x] Manoeuvre protocol: REQUEST PASS / PASSING, REJECT ONCOMING (oncoming cars answer
      until their signal strength shows they have gone past); an answer holds the pass
- [x] Overtake scenario, 3 experiments x 3 seeds: 4 crashes → 0; old oncoming cars: 4
- [x] Replay pages show the pass, the requests and the answers; `./demo.sh overtake`

## Done (Dec 6): potholes

- [x] Simulator: potholes lidar can't see; a wheel crossing one sets a jolt flag; speeds over
      each pothole recorded (over 40 km/h counts as a hard hit)
- [x] ChainBreak: a car that feels one warns the cars behind (HAZARD_POTHOLE, "N m behind
      me", 5 s); warned cars slow to 30 km/h for it; every car that still feels it re-warns
- [x] Pothole scenario, 3 seeds: 6 hard hits → 1; replay pages draw it; `./demo.sh pothole`

## Done (Dec 6): video prep

- [x] Script tightened to 2:46 with overtaking and potholes (`docs/submission.md`)
- [x] Shot list with exact links and commands (`docs/video-shots.md`); cards and the
      gap-matching diagram (`viz/cards.html`); terminal shots (`tools/video-shot.sh`), all
      run on the cars

## Next

- Record the video (your voice-over), Dec 9–11

## Remaining

| Date | Work | Who |
|---|---|---|
| Dec 5–6 | ~~Protocol conformance test, crash-everything fault-isolation demo~~ done Dec 4 | Claude |
| Dec 7–8 | ~~3D replay page~~ done Dec 4 (`viz/3d.html`: chase, driver's seat, overview; fog; Relay rings) | Claude |
| Dec 9–11 | Record and edit the video (your voice-over), upload to YouTube (public) | You (Claude prepares every screen) |
| Dec 12–13 | Devpost page; GitHub repo (noreply email first), made public; clean-clone rerun | You + Claude |
| Dec 14 | Submit | You |
| Dec 15 | Buffer | |

User-side items: join the hackathon on Devpost; YouTube channel; change the myQNX password.
