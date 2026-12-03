# Day 2: world simulator

`sim/world.py` plays the physical world in real time at 100 Hz; every driving decision
is made by the cars. Standard-library Python only (no installs).

- **Road**: one lane plus a hard shoulder (lateral positions 0 m and 3.5 m).
- **Cars**: 4.5 m x 1.8 m, up to 2.5 m/s² acceleration, 7 m/s² braking (wet road),
  0.15 s brake lag. Lane change at 1.5 m/s sideways.
- **Collisions**: equal-mass cars in contact share speed; a fixed obstacle stops the car;
  wrecks skid to a stop at 9 m/s². Nothing passes through anything.
- **Lidar**: 72 beams over 360°, 20 scans a second, ranges from the car's centre.
  Fog cuts the range (35 m in the fog scenario), drops some returns (more at long range)
  and adds 3 cm noise.
- **Radio**: anything a car transmits reaches every car within 300 m after 2–5 ms,
  with 5% loss. Not affected by fog. The receiver is not told who sent it.
- **No GPS**: cars get wheel speed, acceleration, lane and lidar only.
- **Deadlines**: a car that misses a tick keeps its previous command. Every reply's
  latency and every late tick are counted.
- **Output**: `runs/<name>/world.jsonl` (20 frames a second, for the web view) and `summary.json`.

Message format: `sim/wire.py` and `car/include/relay_wire.h` (same layout).

## First result: `sim/scenarios/fog_pileup.json`

Eight cars at 80 km/h, 18 m apart (0.8 s, typical expressway tailgating), dense fog
(lidar sees 35 m), a stalled truck in the lane. Driven by the Mac test cars
(`sim/stub_car.py`), not yet by QNX:

| Drivers | Cars crashed | Worst impacts |
|---|---|---|
| Humans (1.2 s reaction) | 8 of 8 | every car at ~80 km/h |
| Lidar automatic braking (0.25 s reaction) | 8 of 8 | 70–79 km/h |
| Humans + early radio warning ("relay-lite") | **1 of 8** | car 1 into the truck at 47 km/h |

Automatic braking alone does not help: in fog the car ahead is seen too late at this
spacing. The warning sent the moment car 1's lidar sees the truck reaches every car
behind within a few milliseconds, and they stop in time.

"relay-lite" is a throwaway stand-in. The real Relay layer (on QNX, Days 4–6) adds the
message envelope, hop-by-hop relaying beyond radio range, urgency levels and timing guarantees.

(The Python test cars, `sim/stub_car.py`, were removed on Dec 3: keeping the driving
logic in both C and Python by hand was a source of mismatches. The QNX cars are the only
drivers now; see `fleet/run.sh`.)
