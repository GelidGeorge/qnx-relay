# Building on Relay: guide for car makers and app developers

Relay is a car-to-car message layer for QNX 8.0. Your app runs as an ordinary QNX
process on the car, links `librelay`, and exchanges messages with nearby cars. Relay
handles the radio, passing messages on from car to car, duplicate suppression, signing,
and working out where the sender is. It does that without GPS.

```c
#include "relay_api.h"                      /* car/include/, link car/build/aarch64le/librelay.a */

relay_t *r = relay_open();
relay_subscribe(r, MAKERA_T_ROAD_SURFACE, MAKERA_T_ROAD_SURFACE);

struct makera_road rep = { .grip_pct = 55, .surface = 1 };
relay_send(r, MAKERA_T_ROAD_SURFACE, RELAY_MAKER_A, RELAY_NORMAL, 2, &rep, sizeof rep);

struct relay_msg m;
if (relay_recv(r, &m, 100) >= 0 && m.in.where == RELAY_WHERE_AHEAD)
    printf("%u cars ahead, %.1f m: grip %u%%\n", m.in.cars_between, relay_msg_dist_m(&m),
           ((struct makera_road *)m.payload)->grip_pct);
```

Full example: `car/src/maker_a.c`. Library tests: `car/src/relay_selftest.c`.

## API (`car/include/relay_api.h`)

| Call | What it does |
|---|---|
| `relay_open()` | Connects to relayd (`/dev/relay`). |
| `relay_subscribe(r, lo, hi)` | Receive only types `lo..hi` (up to 8 ranges). With no subscription you get every type except beacons. |
| `relay_send(r, type, maker, urgency, hop_limit, payload, len)` | Broadcast. Up to `RELAY_MAX_PAYLOAD` (974) bytes. `EAGAIN`: your urgency's queue is full, so back off. `EPERM`: your app may not send safety messages. `EINVAL`: urgency does not match the type (see below). |
| `relay_recv(r, &m, timeout_ms)` | One message, waiting up to `timeout_ms` (0 = don't wait, -1 = forever). Uses a QNX kernel timeout: no polling. |
| `relay_send_hazard(r, &hz)` | The standard safety message (`struct relay_hazard`, below). Needs the `relay/safety` ability. |
| `relay_get_stats(r, &st)` | Counters for this car. |
| `relay_request_send(r, &q, what, from, to, arg_dm, speed)` | Ask the cars behind you: `MNV_KEEP_GAP`, `MNV_STOP` or `MNV_FOLLOW` (or a lane change). Call again to repeat it; the nonce stays. Passed on up to 8 hops. |
| `relay_request_take(&q, &m)` | Give it every received message; returns 1 if `m` answers `q` and records it, one row per answering car (`q.r[0..q.n-1]`: ACCEPT/REJECT, what, where, distance, `arg`). |
| `relay_request_count(&q, &yes, &no)` | How many cars' latest answer is ACCEPT / REJECT. No row means no answer, never a yes. |
| `relay_request_done(r, &q, speed)` | End the request: the cars go back to their own driving. |
| `relay_reply_send(r, &a)` | Answer someone else's request (ACCEPT with what you'll do, or REJECT with why). |

If relayd restarts (it is supervised by `relay_guard`), the library reconnects on your
next call and restores your subscriptions. Tested: sending works again 11 ms after
relayd was killed. One `relay_t` per thread.

### Asking the cars behind, and reading their answers

```c
struct relay_request q = { 0 };
relay_request_send(r, &q, MNV_KEEP_GAP, lane, lane, 200, speed);  /* keep 20 m, please */
struct relay_msg m;
while (relay_recv(r, &m, 100) > 0) {     /* until a 100 ms silence */
    if (relay_request_take(&q, &m)) {
        int yes, no; relay_request_count(&q, &yes, &no);
        printf("%d accept, %d reject\n", yes, no);
    }
}
relay_request_done(r, &q, speed);
```

Each car decides for itself (`car/src/decide.c`) and a request can only make it more
careful. The full message rules are in [relay-protocol.md](relay-protocol.md).

### Private groups: pairing, convoys and radar (`car/include/relay_group.h`)

Link with `librelay.a` and `-lcrypto`. Cars that open a group with the same code can talk
privately and see where the others are:

```c
relay_group_t *g = relay_group_open(r, "K7Q2-M9XD-4TFA-B8RW", "trailer");   /* code, my name */
for (;;) {
    relay_group_tick(g, now_s, speed, lane, 0);        /* finds members, shares my status */
    while (relay_recv(r, &m, 50) > 0) {
        uint16_t kind; char data[RELAY_GROUP_DATA_MAX]; size_t len; int from;
        if (relay_group_take(g, &m, now_s, &kind, data, &len, &from) == 2)
            ...;                                       /* a private message for the app */
    }
    struct relay_group_member row[RELAY_GROUP_MAX];
    int n = relay_group_radar(g, now_s, row);          /* members, nearest first */
}
relay_group_send(g, RELAY_GM_APP + 0, "fuel stop at the next services", 30);
```

| Call | What it does |
|---|---|
| `relay_group_make_code(code)` | A new random code, 80 bits, to show or send to the cars that should join. |
| `relay_group_open(r, code, name)` | Join or start the group. Keys are made fresh each time. |
| `relay_group_tick(g, now, speed, lane, flags)` | Call a few times a second: announces while members are being found, and shares this car's status once a second. |
| `relay_group_send(g, kind, data, len)` | One encrypted copy to every member (up to 512 bytes, `kind >= RELAY_GM_APP`). |
| `relay_group_take(g, &m, now, ...)` | Give it every received message. Returns 2 with the decrypted message and who sent it. |
| `relay_group_radar(g, now, rows)` | Where the other members are: ahead or behind, distance, cars in between (Relay's lidar positioning), speed, lane, how long since heard. |
| `relay_group_seal(g)` | Stop announcing: no new members, and nothing on the air that marks this car. |

Example app: `car/src/convoy.c` (`convoy -T` runs the library's self-test). The message
formats and the limits are in [relay-protocol.md](relay-protocol.md).

## What every received message tells you (`struct relay_in`)

- `env.type`, `env.maker`, `env.urgency`, `env.hops` (times relayed), `env.age_us`
  (time spent inside cars on the way)
- `where`: `RELAY_WHERE_AHEAD`, `BEHIND` or `UNKNOWN`, relative to *this* car
- `dist_dm`: front bumper to the sender's front bumper (decimetres) when ahead
- `cars_between`: vehicles between you and the sender
- `rssi_dbm`, `rx_mono_ns` (when the radio got it)

Position comes from lidar, not GPS. The car directly ahead measures the same physical
gap with its rear lidar that this car measures with its front lidar. Matching the two
numbers in beacons identifies the car ahead, and chaining the matches gives the ordered
list of cars ahead with distances.

## Urgency: what your app gets, and what it can never do

| Urgency | Who may use it | How it is sent |
|---|---|---|
| `RELAY_SAFETY` | Safety apps only (QNX ability `relay/safety`), and only for safety types `0x0000-0x00FF` | At once, inside your `write`, at your thread's priority. Relayed by every car immediately (relay thread priority 45). |
| `RELAY_NORMAL` | Anyone | Queue served by relayd's transmit thread (priority 22, above every app), rate-limited (100 frames/s per car, own and relayed together, `relayd -m`). |
| `RELAY_BULK` | Anyone | Separate queue, rate-limited (default 50 frames/s per car, `relayd -b`), only when NORMAL is empty. |

The guarantee: **an app cannot delay a safety message**, by flooding the radio or by
keeping the CPU busy:

- Bulk traffic waits in its own rate-limited queue, so it never sits in front of safety.
  Measured: with Maker A flooding map tiles and hogging the CPU on every car, the safety
  send took under 0.5 ms. With one shared queue (`relayd -n`, experiment only), warnings
  waited up to 0.83 s behind tiles (4 s, and 4-5 crashes, while the send queue still ran
  below the apps).
- `/dev/relay` requests are served at the requesting app's priority (QNX priority
  inheritance through message passing), so a busy lower-priority app cannot hold up the
  safety app's request. Measured with QNX kernel traces: relayd served the driver at
  priority 30 while Maker A's busy thread had 79% of the CPU, and the driver was never
  held up by it. With inheritance switched off (`relayd -I`, experiment only), the request
  waited up to 400 ms and the control loop froze 16 times.
- Beacons (where am I) are sent by relayd's own sensing thread, not through any app queue.
- The radio channel is shared by every car, so NORMAL and BULK are rate-limited per car.
  Without that limit, one app flooding NORMAL messages on every car filled the air and 8 of
  8 cars crashed. With it: 1, the same as no flood.
- Your app can't outrank the safety programs. The cars boot with `procnto -P 21`, so an
  ordinary user's thread gets priority 20 at most. QNX's default is 63, above the driver
  (30) and the network stack (21): an app spinning at 63 on every car made all 8 crash.
  The car's controls and raw radio are root only, and relayd restarts within milliseconds
  if it dies. See "crash everything" in [results](results.md).

Who may send safety messages is enforced by relayd, not left to good manners:

- Safety types (`0x0000-0x00FF`) must be sent as `RELAY_SAFETY`, and `RELAY_SAFETY` is only
  for safety types. Anything else is refused with `EINVAL`.
- `RELAY_SAFETY` needs the QNX custom ability `relay/safety`. relayd creates it at start
  (`procmgr_ability_create`) for root processes only, and checks it with
  `iofunc_client_info_able` the first time each app sends a safety message. Car-maker apps
  run as an ordinary user (`on -u qnxuser ./maker_a`), so they get `EPERM`. Tested:
  `relay_selftest` passes as root and as `qnxuser`; Maker A logs its refusal in every busy run.
  A system integrator can grant the ability to a specific app with a QNX security policy.

Rules for app developers:
- Run your app's threads at priority 20 or below (the kernel enforces it; Maker A uses 12 and 20).
- Use `NORMAL` for small periodic data and `BULK` for anything big. Handle `EAGAIN`.
- Don't spin when Relay is unavailable: `relay_recv` returns `-1`; back off.

## Message registry (`car/include/relay_types.h`)

| Range | Owner | Meaning |
|---|---|---|
| `0x0000-0x00FF` | Relay (reserved) | Safety. Always `RELAY_SAFETY`. |
| `0x0100-0x7FFF` | Relay | Standard, non-safety. |
| `0x8000-0xFFFF` | Car makers | Meaning set by the maker named in `env.maker`. Two makers may use the same number for different things. |

Defined types:

| Type | Name | Payload | Notes |
|---|---|---|---|
| `0x0001` | `RELAY_T_HAZARD` | `struct relay_hazard` (kind, severity, gap to hazard, closing speed, speed, lanes blocked, sender's lane and direction) | Sent by ChainBreak when a car's lidar sees danger, every 200 ms, hop limit 8. See *Hazard warnings* below |
| `0x0002` | `RELAY_T_HARD_BRAKE` | `struct relay_hazard` | Reserved |
| `0x0003` | `RELAY_T_MANOEUVRE` | `struct relay_manoeuvre` (op, what, lanes, nonce, speed) | Lane-change and overtaking requests and answers, direct radio range only. See [docs/relay-protocol.md](relay-protocol.md) |
| `0x0100` | `RELAY_T_BEACON` | `struct relay_beacon` (cars ahead, distances) | relayd only, 10 per second, never relayed; apps get `EPERM` |

## Hazard warnings (`struct relay_hazard`)

| Field | Meaning |
|---|---|
| `kind` | `HAZARD_STOPPED_OBJECT`, `HAZARD_HARD_BRAKING`, `HAZARD_COLLISION` (the sender has crashed), `HAZARD_BREAKDOWN` (the sender itself has broken down and stands in its lane) `HAZARD_POTHOLE` (a wheel felt it; `gap_dm` is then how far behind the sender it is), or `HAZARD_OVER`: all clear, the hazard this sender warned about is over (severity `SEVERITY_NONE`, `lanes_blocked` repeats the lanes it had reported) |
| `severity` | `SEVERITY_CAUTION` (traffic braking hard, road still moving), `SEVERITY_DANGER` (something stopped in a lane), `SEVERITY_CRITICAL` (a crash, or more than one lane blocked: the road is closed here) |
| `gap_dm`, `closing_cms`, `origin_speed_cms` | The sender's lidar gap to the hazard, how fast it was closing on it, its own speed |
| `lanes_blocked` | Bit *n* set: lane *n* is blocked. The sender's own lane (unless traffic is only braking), plus every other lane where its lidar sees something standing still. A lane once seen blocked stays in the report while the hazard lasts |
| `origin_lane`, `origin_westbound` | Where the sender is |
| `source` | The evidence behind the warning: `RELAY_SRC_LIDAR`, `RELAY_SRC_RADAR`, `RELAY_SRC_CAMERA`, `RELAY_SRC_WHEEL` (felt by the wheels), `RELAY_SRC_SELF` (the sender's own state: crashed or broken down), `RELAY_SRC_DRIVER` (a person reported it), or 0 if not stated. Relay only carries it; your app decides what each is worth. ChainBreak sets lidar, wheel and self. Radar and camera are for your own perception software: nothing in this repository produces them. |

Every beacon also carries the sender's forward sensors (`sensors`: `RELAY_HAS_LIDAR`, `RELAY_HAS_RADAR`, `RELAY_HAS_CAMERA`) and how far they see right now (`sight_m`, metres). Subscribe to `RELAY_T_BEACON` to read them. No app in this repository acts on them yet.

Lanes are numbered across the road, the same for every car (the car knows its lane
number from its lane-keeping camera, the road's markings and which way it is driving).
The hard shoulder is never reported as blocked by a car standing on it.

How ChainBreak reacts, as an example of using the fields:
- **From a car known to be ahead in this car's queue** (`where == RELAY_WHERE_AHEAD`):
  brake to this car's slot in the queue. If even full braking cannot stop it in time,
  and the lidar shows the hard shoulder clear and no warning says it is blocked, steer
  onto the shoulder.
- **Position unknown** (`RELAY_WHERE_UNKNOWN`, for example oncoming traffic, which is
  never in this car's queue), severity at least `DANGER`, and this car's lane in
  `lanes_blocked`: slow to a speed this car can stop from within 60% of its lidar range,
  allowing for its driver's reaction time. Its own lidar then finds the hazard in time.
- **From behind** (`RELAY_WHERE_BEHIND`): nothing to do.
- Any warning that blocks a lane other than this car's: tell the driver not to overtake.
- **All clear** (`HAZARD_OVER`): ChainBreak keeps a list of the cars whose warnings it is
  acting on, by `env.origin`. An all clear removes that car from the list; when the list
  is empty, it drops the stop point, caution and the no-overtaking flag, and the car
  drives on if its own lidar agrees. An all clear from a car not on the list changes
  nothing: only the car that warned can end its warning.

**Sending an all clear.** When the danger your app warned about is over, send one
`HAZARD_OVER` with `relay_send_hazard`, three times 200 ms apart (radio loss). relayd keeps
your car's id unchanged while you have a safety warning out, so the all clear carries the
same `origin` as the warning. If relayd restarts, the car gets a new id and the cars behind
drop the old warning by their own sense check instead. A crashed or
broken-down car should not send one while it still stands in the lane.

`where` is `BEHIND` only when the originator itself lists this car among the cars ahead
of it. A car behind passing a message on says nothing about where the message came from.

Registered makers (example registry): `0x0A01` Maker A, with types `0x8001`
`MAKERA_T_ROAD_SURFACE` (`struct makera_road`) and `0x8002` `MAKERA_T_MAP_TILE` (bulk).

## On-air envelope (`car/include/relay.h`, 42 bytes, version 3)

`magic 'RY'`, version, urgency, type, maker, origin id, message id, sender id, hops, hop
limit, payload length, age, sender's lidar gaps ahead and behind, sender's speed,
distance and car count back to the origin, flags, send time (ms). Then the payload, then
two 8-byte tags when signing is on: the originator's, and the transmitting car's (hop tag).

- **Privacy:** ids are random and change every 60 s (`relayd -r`). The message counter
  restarts at a random value at each change, so old and new ids can't be linked by
  counting. No GPS position and no number plate is ever sent, and relayd keeps nothing
  about other cars for longer than 10 s.
- **Authenticity:** with `relayd -k KEYFILE`, the originator signs the parts relays never
  change (HMAC-SHA256 via OpenSSL, truncated to 8 bytes). Unsigned or wrongly signed
  messages are dropped. The signed part includes the originator's send time, and signed
  messages more than 1 s old are dropped, so a recorded genuine warning can't be replayed
  later. Every car that transmits a copy also adds a **hop tag** over the whole frame, so
  the fields it fills in on the way (its id, lidar gaps, speed, distance along the chain)
  can't be changed either. A beacon is accepted once: a second copy, re-sent from
  elsewhere with a different signal strength, is ignored. Tested: forged warnings from a
  hacked car made 5-7 cars brake hard without signing, and 0 with it; replayed and
  tampered messages were all dropped. A production system would use per-vehicle
  certificates (IEEE 1609.2) instead of a shared fleet key.
- **Lies from a car that holds the key:** signing proves who sent a message, not that it
  is true. ChainBreak's sense check drops a warning when the car's own lidar can see the
  claimed spot and sees its lane empty there and well past it, and ignores that sender for
  10 s. See [docs/relay-protocol.md](relay-protocol.md) for the full threat list.

## Limits (stated plainly)

- The lidar ordering assumes one lane of traffic, needs the next car to be visible (fog
  thicker than the gap breaks the chain, and then messages arrive with `where =
  UNKNOWN`), and needs uneven gaps (identical spacing is ambiguous).
- With one shared fleet key, a hacked car that extracts it can sign anything, including
  hop tags. The sense check limits what its lies can do; per-vehicle certificates and
  revocation are the real fix.
- The radio is simulated (range, delay, loss, shared 6 Mbit/s channel). It is not the
  real ETSI or SAE message sets. Relay is the in-car layer that would sit on top of a
  real vehicle-to-vehicle radio.
