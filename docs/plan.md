# Relay + ChainBreak — 15-day plan (Dec 1 – Dec 15, 2026)

Hackathon: QNX Global Hackathon, category **Automotive & Mobility**.
Deadline: Dec 15, 2026, 2:00 pm Eastern = Dec 16, 00:30 India time. Target submit: Dec 14.

**Relay**: an open car-to-car (vehicle-to-vehicle) message layer for QNX. Each car runs a
resource manager `/dev/relay`. Fixed message envelope (rotating sender ID, message type with
reserved safety types and car-maker ranges, urgency: safety / normal / bulk, hop limit,
lidar-measured neighbour positions, timestamp, car-maker payload). Messages are passed
backward car to car with duplicate suppression. Safety messages keep their deadline using
QNX priority inheritance. No GPS: positions come from each car's own lidar.

**ChainBreak**: pile-up prevention built on Relay. The story is fog on an Indian expressway:
without Relay 8 cars pile up, with Relay none do.

**Mac side**: world simulator (physics, simulated lidar with fog, radio with range, delay
and loss) and a top-down web view.

Inspired by India's draft rule (Ministry of Road Transport and Highways, Aug 2026, standard
AIS-230) for vehicle-to-vehicle radios in new vehicles. We do NOT claim compliance.

| Day | Date | Work | Checkpoint |
|---|---|---|---|
| 1 | Dec 1 | Repo, license, fleet of QNX cars + timing spike | **PASSED: 8 cars, 0 lost, ~1 ms round trip** |
| 2–3 | Dec 2–3 | World simulator: road, car physics, simulated lidar, fog, radio model; car software on QNX | **DONE Dec 2: 8 QNX cars reproduce the pile-up, 0 missed deadlines** |
| 4–6 | Dec 4–6 | Relay: `/dev/relay`, envelope, backward relaying, urgency levels | **Day 6 checkpoint met early (Dec 2): 8 cars, 1 of 8 crash with Relay vs 8 of 8 without, multi-hop** |
| 7–8 | Dec 7–8 | ChainBreak brake cascade, with/without comparison | |
| 9 | Dec 9 | Top-down web view, recorded runs that replay in a browser | **First version done Dec 2** |
| 10 | Dec 10 | Stress tests, kernel-trace timing proof | |
| 11 | Dec 11 | Codelab: running a QNX fleet at full speed on Apple Silicon | |
| 12 | Dec 12 | README, build instructions, "Evidence of QNX use" | |
| 13–14 | Dec 13–14 | Video (under 3 min), Devpost page, submit | |
| 15 | Dec 15 | Buffer | |

Cut order if behind: AI incident report → shoulder escape → stress tests → fewer cars.
