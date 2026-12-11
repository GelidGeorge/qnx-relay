# Relay protocol, version 3

This document defines how cars talk to each other over Relay:
- what is sent on the radio
- who may send what
- how a car must react
- what an attacker can and can't do

The C definitions are in `car/include/relay.h`; how to write an app is in
[relay-developer-guide.md](relay-developer-guide.md).

## The three rules

1. **Safety first, by the kernel.** Safety messages (types `0x0000-0x00FF`) are sent at once,
   at the sending app's priority (QNX priority inheritance through message passing). Only a
   program holding the QNX ability `relay/safety` may send them. Everything else waits in
   queues below them.
2. **Nothing unsigned, nothing old, nothing changed.**
   - Every message carries the originator's tag, and every copy on the air carries the
     transmitting car's hop tag.
   - Messages more than 1 s old are dropped.
   - A beacon counts once.
3. **A message can only make a car more careful.** A message may make a car slow down,
   stop, or not overtake. No message can make a car speed up into something, change lane,
   or brake with someone close behind. Those need the car's own sensors to agree. Signing
   can't stop a hacked car that holds the key from lying, so this rule is what keeps its
   lies from causing a crash.

## Frame on the air

| Bytes | Field | Notes |
|---|---|---|
| 42 | envelope (`struct relay_env`) | magic `RY`, version 3, urgency, type, maker, origin id, message id, sender id, hops, hop limit, length, age, sender's lidar gaps ahead and behind, sender's speed, distance and cars back to the origin, flags, send time |
| `len` | payload | depends on `type` |
| 8 | originator's tag | first 8 bytes of HMAC-SHA256(key, envelope with the fields cars fill in set to zero, then the payload). Covers the send time. Flag `SIGNED` |
| 8 | hop tag | first 8 bytes of HMAC-SHA256(key, the 3 bytes `hop`, then the frame up to and including the originator's tag). Flag `HOPSIG` |

All fields are little-endian and packed (no padding). The `hop` prefix means a hop tag can
never be passed off as an originator's tag.

Fields filled in by each car that transmits a copy: `sender`, `hops`, `age_us`,
`gap_ahead_dm`, `gap_behind_dm`, `speed_cms`, `chain_dm`, `chain_cars`, `flags`.

Receiving, in this order:
0. Drop if the frame is malformed or breaks the sending rules (`rx_bad`): wrong magic or
   version, shorter than the envelope, `len` longer than the frame, no such urgency, a
   safety type (`0x0000-0x00FF`) at any urgency but SAFETY or SAFETY with any other type,
   hop limit over 16, or `hops` already past the hop limit. No car sends these.
1. Drop if the hop tag is missing or wrong (`tampered`).
2. Drop if the originator's tag is missing or wrong (`bad_sig`).
3. Drop if it was sent more than 1 s ago, or is dated more than 1 s in the future (`stale`).
4. Drop if this car has seen `(origin, message id)` in the last 10 s (`dup`). A beacon
   must also have `hops == 0` and `sender == origin`.
5. Work out where the originator is (ahead in this car's queue, behind, or unknown).
6. Deliver it to subscribed apps, and pass it on if `hops < hop limit`.

A copy of a message already taken in may be dropped before any signature check (step 4
early), as long as nothing is done with it: it costs no crypto time.

**Sending limits.** Messages are sent at once at SAFETY urgency. NORMAL and BULK wait in
queues, and each car sends at most 100 NORMAL and 50 BULK frames a second, its own and
relayed copies together. The radio channel is shared by every car, and without a limit one
app flooding messages fills the air, so safety frames wait there, where no car's queues
can help. Our fleet test: an app on every car flooding NORMAL messages, 8 crashes of 8
before the limit, 1 after. Real V2X does the same: ETSI decentralized congestion control
limits each station's rate, and 802.11p's EDCA gives safety frames first access.

Ids are random and change every 60 s. The message counter restarts at a random value
each time, so old and new ids can't be linked. One exception, so that a car can end
its own warning (see "All clear" below), the id does not change within 5 s of the car's own
last safety message. A restarted relayd takes a new id: keeping the old one across a restart
was tried, and when every car's relayd restarted at once, cars were ordered wrongly for a
moment (2-4 crashes instead of 1 in the crash-everything test). A warning out at a restart
ends by the receivers' sense check.

## Message types

| Type | Name | Sent by | How often | Hop limit |
|---|---|---|---|---|
| `0x0001` | `HAZARD` | a car whose own lidar sees danger, that has crashed, or whose wheel felt a pothole | every 200 ms while it lasts (pothole: for 5 s); then 3 all-clear messages (kind `OVER`), 200 ms apart | 8 |
| `0x0003` | `MANOEUVRE` | a car changing lane, and the cars answering it | requests every 200 ms; answers when something changes | 0 (direct range) |
| `0x0100` | `BEACON` | relayd itself | 10 per second | 0, never relayed |
| `0x0101` | `PRIVATE` | any app, through `relay_group_*` | as the app needs (NORMAL urgency) | 4 |
| `0x8000+` | car maker's own | car-maker apps (ordinary users) | their own | their own (NORMAL or BULK only) |

### BEACON (`struct relay_beacon`)

Besides the list of cars the sender hears ahead, a beacon carries:
- `sensors`: which forward sensors the sender has: lidar, radar, camera (one bit each)
- `sight_m`: how far those sensors see right now, in metres (short in fog)

Relay carries these so that cars with different sensors can tell each other what they can
and cannot see. The cars in this repository all report lidar and their current lidar range.
No app here acts on another car's `sight_m` yet.

### HAZARD (`struct relay_hazard`)

Fields:
- `kind`: stopped object, hard braking, collision, pothole, breakdown, or all clear (`OVER`)
- `source`: the evidence behind the report: lidar, radar, camera, wheel sensor, the
  sender's own state (crashed or broken down), its driver, or not stated. Relay does not
  rank them; the receiving app does. Only lidar, wheel and own state are produced here;
  radar and camera are defined for perception software that this repository does not contain
- `severity`: caution, danger or critical
- the sender's gap to the hazard and how fast it is closing
- the sender's speed
- `lanes_blocked`
- the sender's lane and direction

What a receiving car does depends on where the sender is:

| Where the sender is | Receiving car's reaction |
|---|---|
| Ahead in this car's queue | Brake to this car's slot in the queue. If full braking can't stop it in time, steer onto the hard shoulder, but only if its own lidar shows the shoulder clear. |
| Unknown (oncoming traffic, or not located yet), with severity at least danger and this car's lane blocked | Slow to a speed it can stop from within what its lidar sees. |
| Behind | Nothing. |
| Any position, with a lane other than this car's blocked | Don't overtake. |
| Ahead in this car's queue, kind pothole, in this car's lane | Slow to 30 km/h by the time it gets there, then speed up again. |

**Potholes.** No lidar or camera sees a pothole under water, but a wheel feels it: the
suspension's jolt. The car then sends `kind` pothole, severity caution, for 5 s, with
`gap_dm` meaning how far *behind* its front bumper the pothole is (it has driven on), and
`lanes_blocked` holding the pothole's lane (still drivable). A car behind works out where it
is from Relay's distance to the sender minus that gap. Every car that still feels it sends
the warning again, so it lives on for later cars. Nothing can check a pothole warning, so
a false one can only slow cars to 30 km/h for a few seconds.

**All clear (`kind` OVER).** A warning says when it starts; this says when it ends. When
the danger a car warned about is over (its own lidar no longer sees it, for example the
car ahead that braked has driven on), it sends `kind` OVER, severity NONE, with
`lanes_blocked` repeating the lanes it had reported, 3 times 200 ms apart. It is relayed
like any hazard. A receiving car:

- keeps a list of the cars whose warnings it is acting on (by origin id);
- removes the sender from that list; an OVER from a car not on the list changes nothing;
- when the list is empty, drops the stop point, the blocked lanes, caution and the
  no-overtaking flag, and drives on, **if its own lidar agrees**: braking it started for
  something its lidar sees stays until that is over too;
- while other warnings stand, rebuilds its stop point from those alone.

Only the car that warned can end its warning: an OVER is signed like any message and
counts only for its origin id, so a lying car can end nothing but its own warnings. A
crashed or broken-down car never sends OVER while it stands there. Without OVER, a car
warned of hard braking far ahead stopped where the queue would end and waited until its
own lidar could see that spot clear, which in fog could be never.

A car that braked on its own lidar drives on after 1 s, when no warning stands, once the
vehicle ahead pulls away (faster than 2 m/s, gap opening, and not slowing down again: a
wreck pushed along by a crash slows), or once something that stood still in plain view
has left the lane. A vehicle that drove out of sight does not count: in fog, a wreck the
lidar can't see yet may stand beyond it. A vehicle standing still ahead never counts as over.

**Sense check.** A warning is a claim about the road. When the car's own lidar can see the
claimed spot (within 80% of its range) and sees its lane empty there and 25 m past it for
0.5 s, the claim is false:
- The car drops the warning and drives on.
- It ignores that sender for 10 s. In production it would report the sender so its
  certificate can be revoked.

In thick fog the lidar can't see that far, so the warning stands: it errs on the careful
side.

### MANOEUVRE (`struct relay_manoeuvre`): asking for a gap

```
requester (its lane blocked ahead)            cars in the lane it wants
  REQUEST  MAKE_GAP, from lane, to lane, nonce ──▶
                                                each car near it (its own lidar sees the
                                                requester within 25 m) decides by itself:
                                                  requester behind me → SPEED_UP, if 30 m
                                                    of my lane ahead is clear
                                                  requester level or ahead → SLOW_DOWN, if
                                                    nothing within 20 m behind me
  ◀── ACCEPT SPEED_UP | SLOW_DOWN   or   REJECT NO_ROOM_AHEAD | TRAFFIC_BEHIND | BRAKING
  (requests keep coming every 200 ms; a helper keeps helping for 1 s after the last one,
   and stops at once with REJECT NOT_SAFE_NOW if its own sensors no longer agree)
  own lidar sees the gap → changes lane
  DONE ──▶  helpers go back to normal          (CANCEL if it gives up after 8 s)
```

| `op` | `what` |
|---|---|
| `REQUEST` | `MAKE_GAP`, `PASS` or `PASSING` (overtaking, below) |
| `ACCEPT` | `SPEED_UP` or `SLOW_DOWN` (a helper changes its cruise speed by at most 4 m/s, gently) |
| `REJECT` | `NO_ROOM_AHEAD`, `TRAFFIC_BEHIND`, `BRAKING`, `NOT_SAFE_NOW` or `ONCOMING` |
| `CANCEL`, `DONE` | none |

When the requester may move: the lane is empty beside it (its own length plus 6 m, ahead
and behind), nothing is coming up behind in that lane within 1.5 s plus 6 m, nothing ahead
in that lane is less than 3 s away, and the lane goes the same way and isn't reported
blocked. **An ACCEPT is never enough.** If something appears beside the car while it
moves, it stays in its lane.

### MANOEUVRE: overtaking through the oncoming lane

```
overtaking car (stuck behind slower traffic)   cars in the lane it wants
  REQUEST  PASS, from lane, to lane, nonce ──▶   only cars coming the OTHER way in to_lane:
                                                   REJECT ONCOMING ("I'm in that lane,
  ◀── REJECT ONCOMING                               coming towards you"), on every request
                                                   until its signal strength has peaked and
                                                   fallen 6 dB: they have gone past each other
  any answer: no pass for the next 1 s
  asked at least 0.5 s, no answer for 1 s, own lidar sees the lane clear → pulls out
  REQUEST  PASSING (every 200 ms while out) ──▶   an oncoming car that hears it also slows
                                                   down: a car may be in its lane ahead
  an answer arrives before it has drawn level with the car it is passing → drops back
  DONE ──▶
```

Messages can only hold a pass back, end it early, or slow an oncoming car. They can never
start one. **Silence is not permission**: an old car without Relay can't answer, so the
overtaking car still needs its own lidar to see the lane clear, exactly as without Relay.
In fog that is only 35 m, so Relay removes the head-on crashes with cars that have it and
changes nothing about cars that don't.

Three more checks come from the overtaking car's own side:

- **The car behind.** Before pulling out, the car checks its rear lidar for a car closing
  in the other lane. Its REQUEST PASS also reaches the cars behind it in its own lane; each
  answers ACCEPT KEEP_ROOM ("I'll keep room behind the car you're passing and won't
  overtake") and holds its own pass while this one is out, so two cars never pull out
  together and the passer always has a gap to return to.
- **How far away the oncoming car is.** REJECT ONCOMING carries the oncoming car's speed.
  Its signal strength gives a rough distance (free space: -40 dBm at 1 m, 20 dB weaker for
  every tenfold distance). The overtaking car waits until the two would have met, plus
  0.5 s, then checks again: wait for it to pass, then go. The estimate is rough, so it only
  ever lengthens the wait; the lidar check still decides.
- **Clear-road rule** (driving option `-R`). The car pulls out only if it can see enough
  clear road for the whole pass: (time to pass + 1.5 s margin) x (its speed + the oncoming
  speed, at least 25 m/s, 90 km/h). At 80 km/h past a 50 km/h car that is several hundred
  metres, so in fog it never overtakes. This is the rule a careful human driver follows
  (India's driving regulations 2017, reg. 14(5): overtake only when the road ahead is clear
  for a long enough distance).

**Why this protocol isn't for the last second.** An emergency, such as a car directly
ahead crashing, leaves well under a second. Messages cross in a few milliseconds, but
opening a gap physically takes seconds. So in an emergency each car acts on its own
sensors alone: braking, or the hard shoulder if its lidar shows it clear. The manoeuvre
protocol uses the seconds that Relay's early warning buys. A car hears "lane blocked 300 m
ahead" long before it can see anything, and can get out of that lane before it becomes the
next car standing in the fog.

### MANOEUVRE: requests to the cars behind (KEEP DISTANCE, STOP, FOLLOW ME)

A car can ask the cars behind it in its lane to do something. Each one decides for itself
and answers; the requester sees every answer, grouped by car.

```
requesting car                               each car behind it in the same lane
  REQUEST KEEP_GAP  arg = gap          ──▶     ACCEPT KEEPING  arg = the gap it will keep
  REQUEST STOP      arg = stop point   ──▶    ACCEPT STOPPING arg = metres to its own stop point
  REQUEST FOLLOW    speed = requester's ──▶    ACCEPT KEEPING, or
                                               REJECT TOO_FAST (can't stop from that speed in
                                               what it sees), REJECT RISK (advisor rates it
                                               above 0.7), REJECT BRAKING (already braking)
  repeated: STOP every 200 ms, others every 1 s; each answer re-sent on a change or after 1 s
  DONE ──▶                                     the request ends; cars go back to their own driving
```

- **Who answers.** Only cars that Relay places BEHIND the requester in the same lane (from
  the sender's beacon list: distance and the cars in between). Requests and answers are
  passed on up to 8 hops, so the 7th car back still hears and is heard.
- **What an answer can do.** Like every message, a request can only make a car more
  careful: a bigger gap, a lower speed, an earlier stop. ACCEPT KEEPING uses the larger of
  the asked gap and the car's own minimum (speed x (reaction + 0.6 s) + 3 m), made bigger
  still when the advisor rates the risk higher. STOP is accepted at a point short of the
  requester: the stop point less a car length and spacing for each car in between. FOLLOW
  never raises a car's speed above what it would drive anyway.
- **Grouping.** librelay keeps each request's latest answer per car (`relay_request_take`,
  up to 16 cars), so an app sees "cars 2-7 accept, keeping 33 m" rather than a stream of
  repeats. See the [developer guide](relay-developer-guide.md).
- **Silence.** A car that doesn't answer is a car without Relay, or out of range. The
  requester still drives on its own sensors; a request never moves the requester.

| Field | KEEP_GAP | STOP | FOLLOW |
|---|---|---|---|
| `what` | 4 | 5 | 6 |
| `arg` (decimetres) | gap | stop point ahead of the requester's front | follow gap |
| `speed_cms` | requester's speed | requester's speed | speed to follow at |
| ACCEPT `act` / `arg` | KEEPING (4) / gap kept | STOPPING (5) / m to its stop | KEEPING (4) / gap kept |
| REJECT `why` | never | never | TOO_FAST (6), RISK (7), BRAKING (3) |

### PRIVATE: pairing and convoy groups (`relay_group.h`)

Every other Relay message is a broadcast any car can read. A **private group** is two or
more cars that know the same code (shown on the lead car's dashboard, printed on a trailer,
sent by a fleet office). The library `relay_group_*` does all of this inside `PRIVATE`
messages, so relayd carries them like any app data and cars outside the group pass them on
without being able to read them.

```
first byte   rest of the payload
1 HELLO      X25519 public key (32) | tag (8) = HMAC-SHA256(code key, "hello" | public key)
2 KEY        counter (8) | AES-256-GCM(link key: my sending key, 32) | tag (16)
3 DATA       counter (8) | AES-256-GCM(sending key: kind (2) | message) | tag (16)
```

- **Finding each other.** A member sends HELLO every 0.5 s for its first 5 s, then every
  2 s for late joiners, until the app seals the group (`relay_group_seal`). A HELLO whose
  tag doesn't match the receiver's code is another group's: ignored.
- **Link key, per pair of members.** X25519 between the two fresh public keys, then
  HKDF-SHA256 with both public keys as salt and the code's key mixed in. A car that doesn't
  know the code can't compute it, even if it sends its own HELLO.
- **Sending key, per member.** A random AES-256 key made when the app starts. The member
  sends it to each other member in a KEY message under their link key, whenever it hears
  that member's HELLO.
- **Private messages.** DATA under the sender's sending key: one copy for the whole group.
  It carries **no member id and no group id**: a receiver tries the sending keys it holds
  (at most 8) and the one whose tag verifies names the sender. So an outsider can't tell
  which cars are in a group from its messages, and rotating radio ids stay unlinkable.
- **Replays.** Each counter is accepted once: it must be newer than any seen, or among the
  last 64 and not yet seen (messages take different paths and overtake each other).
- **New keys every start.** Public keys and sending keys are made fresh each time, so
  recording the traffic and learning the code later opens nothing.
- **Radar.** DATA kind 1 is a member's status (speed, lane, name), sent once a second.
  relayd's position for that message (ahead or behind, distance, cars in between, from
  lidar) gives every member a table of where the others are. Nothing about position is
  sent: it is measured.
- **Limits.** The code must be long and random (`relay_group_make_code`: 16 characters,
  80 bits). With a short PIN, a car present while the group forms could guess it from one
  HELLO and join; production would use a password-authenticated key exchange (SPAKE2) or
  per-vehicle certificates for that step. HELLOs carry a public key that stays the same
  for the app's run, so an announcing car can be followed until the group is sealed. A
  member that leaves still holds the keys: to remove it, start a new group with a new code.
  Private messages are NORMAL urgency and can never be safety messages; a private message,
  like any message, may only make a car more careful.

## What an attacker can do, and what stops it

The results are medians over 3 runs on 8 QNX-enabled cars; see [results.md](results.md).

| Attack | Defence | Result |
|---|---|---|
| Forge a warning without the key | originator's tag | all dropped; 0 cars brake |
| Replay a recorded genuine warning | signed send time, 1 s limit | all dropped |
| Change the fields cars fill in (gaps, distance, sender) and re-send | hop tag | all dropped |
| Re-send a genuine beacon from elsewhere, to fake signal strength | a beacon counts once | ignored |
| A hacked car **with the key** lies: "stopped object ahead" | sense check, then ignore that sender | cars that can see the spot drop it; fewer cars stop |
| A hacked car **with the key** sends fake ACCEPTs to lane-change requests | own-lidar rule: ACCEPT never moves anyone | no effect; a naive "move on ACCEPT" design caused a side collision |
| An app floods ordinary messages to fill the shared channel | per-car rate limit on NORMAL and BULK | no effect on safety (before the limit: 8 crashes of 8) |
| Jam the radio | resend every 200 ms, several paths; each car's own lidar always works | half the messages lost: no change. All lost: the same as having no Relay, never worse |
| Read, change or replay a private group's messages (a car outside the group, even one holding the fleet key) | per-group keys (X25519 + the group's code), AES-256-GCM, counter window | 0 of about 400 opened per run; changed and replayed copies dropped (self-test) |
| Extract the shared key from one car (`relayd -k`) | none in shared-key mode | use certificate mode, below |

### Per-vehicle certificates (`relayd -c CERTDIR`)

The shared key above is one secret on every car. Certificate mode removes it: each car holds
its own ECDSA P-256 private key and a certificate (its public key, signed by the fleet's
certificate authority). Code: `car/src/relay_cert.c`, `car/include/relay_cert.h`,
`fleet/make-certs.py`.

After the payload, in place of the two 8-byte tags:

| Bytes | Field | Meaning |
|---|---|---|
| 64 | originator's signature | ECDSA P-256 over SHA-256 of what the originator's tag covers (the parts no relay changes, and the send time). Flag `CERT` |
| 105 | originator's certificate | number (4), last valid second (4), public key (33, compressed), the authority's signature (64) |
| 64 | transmitter's signature | over `hop` and the whole frame before it |
| 105 | transmitter's certificate | only on relayed copies (flag `HOPCERT`); a frame sent by its originator needs one certificate |

A car drops a frame when: a certificate is not signed by the authority or is out of date
(*bad signature*); a signature does not match (*bad signature*, or *changed on the way* for
the transmitter's); a certificate's number is on the car's revocation list (*revoked*); the
send time is more than 1 s off (*replay*); or the Relay id it uses was heard in the last 2 s
with a different certificate (*id clash*: a car speaking under another car's id).

Measured on 8 QNX-enabled cars, 7 December 2026 (one run each; `runs/sec-cert-*`):

| Attack | Result |
|---|---|
| Forged warnings with a guessed tag | 132 dropped as bad signature; 0 cars brake |
| Forged warnings, correctly signed with a key pair and certificate the attacker made itself | 132 dropped as bad signature; 0 cars brake |
| A real car, with its own valid certificate, sends warnings under the lead car's id | 114 dropped as id clash; 0 cars brake |
| Genuine messages re-sent with the fields cars fill in changed | 252 dropped as changed on the way; the run ends as without the attack |
| A real car lies under its own id ("stopped object ahead", clear road) | accepted, as it must be: 5 cars brake, the sense check ends it |
| The same car, after its certificate number is put on the revocation list | 799 of its messages dropped; 0 cars brake |

Cost on the QNX-enabled cars: one signature takes about 19 µs and one check about 54 µs (`openssl
speed ecdsap256` on a car). Worst safety send, app to radio, over three fog runs: 0.26 to
0.63 ms, the same range as shared-key mode. Frames grow by 233 bytes (sent by the
originator) or 338 bytes (relayed), so the radio channel was busy 14.7% of the time
instead of 6.1%. Every scenario gave the same crash counts as in shared-key mode.

This follows the approach of IEEE 1609.2 (ECDSA P-256, certificates from an authority,
revocation). It is not an implementation of that standard, and these are its limits:
- The certificate format is our own, not the standard's.
- One certificate per car, so its number links a car's messages even though its Relay id
  rotates. The standard uses many short-lived pseudonym certificates for privacy.
- The revocation list is a file each car reads at start (`CERTDIR/revoked`); nothing
  distributes it on the air, and ChainBreak's sense check does not yet report a liar.
- The authority is a key file on the laptop (`runs/certs/ca.key`), not a hardware module.
- The id rule protects an id only while its owner is being heard; a car out of range for
  2 s can have its old id reused by someone else (its old messages are past replay by then).
- All other results in this repository were measured in shared-key mode.

## Timings

| What | Value |
|---|---|
| Beacons | 10 per second |
| Hazard resend | every 200 ms while it lasts |
| Freshness limit | 1 s old, or 1 s in the future |
| Hop limit | at most 16 (hazards and requests to cars behind: 8; other manoeuvres and beacons: 0) |
| Sending limits per car | NORMAL 100 frames/s, BULK 50 frames/s (own and relayed together); SAFETY none |
| Duplicate memory | 10 s |
| Id change | every 60 s |
| Sense check | 0.5 s of clear view, within 80% of lidar range; liar ignored for 10 s |
| Manoeuvre | request every 200 ms, give up after 8 s, help lasts 1 s after the last request, speed change at most 4 m/s at 1 m/s² |
| Requests to cars behind | STOP every 200 ms, others every 1 s; passed on up to 8 hops; an accepted request lasts 2 s after the last copy; up to 16 answers grouped per request |

## How Relay maps to the V2X standards

Relay is a message layer written for this project, not an implementation of a standard.
Its messages do the jobs the standard ones do, so a production version would carry them in
the standard formats. What corresponds to what, and where Relay differs on purpose:

| Job | Relay | US (SAE J2735, IEEE 1609) | Europe (ETSI ITS) |
|---|---|---|---|
| "I am here", 10 a second | `BEACON` | Basic Safety Message (BSM) | Cooperative Awareness Message (CAM) |
| A hazard, repeated while it lasts | `HAZARD` | J2735 event messages | Decentralized Environmental Notification Message (DENM) |
| The hazard is over | `HAZARD` kind `OVER`, from the car that warned | | DENM cancellation, by the station that sent it |
| A car proves a warning false | sense check: dropped, sender ignored (local only) | | DENM negation (sent on the air, by another station) |
| Asking for a gap, overtaking, KEEP DISTANCE, STOP, FOLLOW ME | `MANOEUVRE` | | Manoeuvre Coordination Service (still being standardised) |
| Signing, certificates, changing ids | HMAC fleet key or ECDSA P-256 certificates (`relayd -c`), id every 60 s | IEEE 1609.2 certificates, pseudonym certificates | ETSI TS 103 097 certificates, pseudonyms |
| Sending further than one radio hop | hop by hop down the queue, up to 8 hops | | GeoNetworking: to every car inside an area on the map |
| Not flooding the shared channel | fixed limits: 100 NORMAL and 50 BULK frames a second | | Decentralized Congestion Control (DCC): the limit follows how busy the channel is |
| The radio | `/dev/radio`, simulated | DSRC (802.11p) or C-V2X | ITS-G5 (802.11p) or C-V2X |

**Different on purpose: no GPS.** The standards place a car by its satellite position.
Relay places it by order in the queue: each car's lidar gaps, matched from both ends (see
BEACON). Satellite positions in a fog bank on a highway are good to a few metres at best,
about a car length, and drift together under bridges and in cuttings; "two cars ahead of
me, 31 m" is what a car needs to brake for its slot. A production version would carry both.

**Not done yet:** the standard encodings (ASN.1) of the messages above; the limit following
how busy the channel is, as DCC does; sending to an area on the map; negation sent on the
air.

## Conformance test

`fleet/conformance.sh` checks an implementation against this document on two QNX-enabled cars:
- Car 1 is the tester. It runs no relayd and talks straight to the radio. It builds frames
  by hand, good and bad, and signs them with its own code, written from this document.
- Car 2 runs the relayd under test, plus an app that reports back over Relay what it was
  given (an ACK per message) and relayd's counters.

Each case says what must happen: delivered or not, passed on or not, with which fields,
and which counter goes up. Source: `car/src/relay_conformance.c`.

| Group | Checks |
|---|---|
| What the device under test sends | beacons 10 a second, well formed, both tags valid, never relayed; its hazards SAFETY, hops 0, tags valid, send time within 100 ms |
| Must be taken in | a signed hazard is delivered once and passed on once with hops +1, the hop limit, send time, payload and originator's tag unchanged, its own hop tag, the age added; a copy from another car (hops 2), passed on with hops 3; hops == hop limit is delivered but not passed on; a manoeuvre (hop limit 0) is not passed on; a car-maker message is passed on through the queue with its maker kept |
| Must be dropped, with the right counter | wrong or missing originator's tag; wrong or missing hop tag; a car-filled field changed; 2 s old; 2 s in the future; wrong magic or version; `len` too long; too short; each urgency rule; hop limit 200; hops past the limit; a beacon claiming to be relayed or sent in another car's name; the same frame again |
| Garbage | 3,000 random frames, half shaped like Relay frames: nothing delivered or passed on, relayd never restarts |

Results: today's relayd passes 35 of 35. This morning's relayd (Dec 4) passed 28. It
delivered and passed on a message dated 2 s in the future, messages breaking the urgency
rules (including a car-maker message at SAFETY urgency, which every car would then pass on
at safety priority), and hop limit 200. It also counted a beacon claiming to be relayed as a
duplicate rather than as malformed (it was dropped either way). All 7 are now fixed and
written into the receive rules above.
