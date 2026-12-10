# Day 4: Relay on QNX, and ChainBreak first cut

## What Relay is

`relayd` (car/src/relayd.c) is a QNX resource manager at `/dev/relay`. Any program on
the car opens it, writes a message (type, urgency, hop limit, payload) and reads
messages from other cars. API and on-air format: `car/include/relay.h`.

```
 apps: ChainBreak (in driver), car-maker apps ...      open/read/write/devctl /dev/relay
 relayd   dispatch thread   SAFETY writes go to the radio inside the write call, at the
                            writing app's priority (QNX message passing)
          relay-rx    (45)  duplicates dropped; where-is-the-sender; deliver; relay SAFETY at once
          relay-sense (25)  own speed + lidar gaps ahead/behind; beacon 10x a second; id rotation
          relay-txq   (15)  NORMAL then BULK queue (BULK rate-limited)
 carlink  /dev/radio  /dev/vehicle/*
```

**Envelope** (38 bytes): message type (0x00xx safety, reserved; 0x8000+ car-maker
defined with a maker id), urgency (safety / normal / bulk), rotating sender id (privacy;
changes every 60 s), originator id + message number (duplicate suppression), hop count
and hop limit, time spent inside cars so far, the sender's lidar gaps ahead and behind,
speed, and the distance and number of cars back to the originator.

## Knowing who is ahead, without GPS

Every car beacons its lidar gap ahead and behind. The car directly ahead of me measures
**the same physical gap** with its rear lidar that I measure with my front lidar, so the
two numbers agree to centimetres. That match (plus signal strength as a sanity check, and
"a car that already lists me as ahead of it is behind me") tells me which radio id is the
car in front. Each car then adds the list its predecessor beacons, so every car has an
ordered list of the cars ahead with distances. Lidar gaps are held for 0.3 s through fog
dropouts. Measured: car 3 put car 1 at 42.4 m (true 42.5 m).

Limits, stated plainly: this needs real gap differences between cars (identical spacing is
ambiguous; real traffic is never identical), lidar that can see the next car (fog thicker
than the gap breaks the chain; then messages arrive "position unknown"), and one lane.

## ChainBreak (first cut, inside `driver -r`)

- When the car's own lidar sees a hazard (or it has crashed), it broadcasts a SAFETY
  hazard message every 200 ms, hop limit 8.
- A hazard message from a car known to be AHEAD makes the car brake automatically. It
  doesn't just slam the brakes: it aims to stop at its own slot in the queue, from the
  distance to the hazard and the number of cars that will stop in front of it
  (unknown count: assume a packed queue, which only ever brakes harder).

## Results: 8 QNX cars, dense fog, stalled truck

| Scenario | Drivers | Without Relay | With Relay + ChainBreak |
|---|---|---|---|
| radio range 300 m | humans | 8 of 8 crash | **1 of 8** (car 1, into the truck) |
| radio range 300 m | lidar automatic braking | 8 of 8 | **1 of 8** (car 1 at 73 km/h) |
| radio range 50 m (multi-hop) | humans | 8 of 8 | **1 of 8** |
| radio range 50 m (multi-hop) | lidar automatic braking | 8 of 8 | **1 of 8** |

Multi-hop run (50 m radio): all 7 cars behind were warned within 10 ms of car 1's
warning; car 8 got it after 3 hops. Each car knew the hazard's distance and the cars in
between exactly (car 2: 50.7 m / 1 car ... car 8: 186.2 m / 7 cars). All 7 stopped with
3-7 m between cars.

Timing inside the cars: safety message from app write to radio, worst 71 µs; radio in to
relayed copy out, worst 99 µs; driving decision, mean 35 µs; 0 missed control deadlines.
Picking a warning up took up to ~10 ms because ChainBreak checks `/dev/relay` once per
100 Hz tick (the brake command is only applied per tick anyway).

Reproduce:

    ./fleet/fleet.sh up 8 && ./fleet/run.sh --deploy
    ./fleet/run.sh sim/scenarios/fog_pileup_multihop.json without human
    ./fleet/run.sh sim/scenarios/fog_pileup_multihop.json with human+relay
    RELAY_OPTS=-v ./fleet/run.sh ...      # relayd prints its list of cars ahead once a second
