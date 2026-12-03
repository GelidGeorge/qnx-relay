# Relay protocol, version 3

This document defines how cars talk to each other over Relay:
- what is sent on the radio
- who may send what
- how a car must react
- what an attacker can and can't do

The C definitions are in `car/include/relay.h`; how to write an app is in
[relay-developer-guide.md](relay-developer-guide.md).

## The three rules

1. **Safety first, by the kernel.** Safety messages (types `0x0000–0x00FF`) are sent at once,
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
| 8 | originator's tag | HMAC-SHA256 (truncated) over the envelope **without** the fields cars fill in on the way, plus the payload. Covers the send time. Flag `SIGNED` |
| 8 | hop tag | HMAC-SHA256 (truncated) by the transmitting car over everything before it. Flag `HOPSIG` |

Fields filled in by each car that transmits a copy: `sender`, `hops`, `age_us`,
`gap_ahead_dm`, `gap_behind_dm`, `speed_cms`, `chain_dm`, `chain_cars`, `flags`.

Receiving, in this order:
1. Drop if the hop tag is missing or wrong (`tampered`).
2. Drop if the originator's tag is missing or wrong (`bad_sig`).
3. Drop if it was sent more than 1 s ago (`stale`).
4. Drop if this car has seen `(origin, message id)` in the last 10 s (`dup`). A beacon
   must also have `hops == 0` and `sender == origin`.
5. Work out where the originator is (ahead in this car's queue, behind, or unknown).
6. Deliver it to subscribed apps, and pass it on if `hops < hop limit`.

Ids are random and change every 60 s. The message counter restarts at a random value
each time, so old and new ids can't be linked.

## Message types

| Type | Name | Sent by | How often | Hop limit |
|---|---|---|---|---|
| `0x0001` | `HAZARD` | a car whose own lidar sees danger, or that has crashed | every 200 ms while it lasts | 8 |
| `0x0003` | `MANOEUVRE` | a car changing lane, and the cars answering it | requests every 200 ms; answers when something changes | 0 (direct range) |
| `0x0100` | `BEACON` | relayd itself | 10 per second | 0, never relayed |
| `0x8000+` | car maker's own | car-maker apps (ordinary users) | their own | their own (NORMAL or BULK only) |

### HAZARD (`struct relay_hazard`)

Fields:
- `kind`: stopped object, hard braking, or collision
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
| `REQUEST` | `MAKE_GAP` |
| `ACCEPT` | `SPEED_UP` or `SLOW_DOWN` (a helper changes its cruise speed by at most 4 m/s, gently) |
| `REJECT` | `NO_ROOM_AHEAD`, `TRAFFIC_BEHIND`, `BRAKING` or `NOT_SAFE_NOW` |
| `CANCEL`, `DONE` | none |

When the requester may move: the lane is empty beside it (its own length plus 6 m, ahead
and behind), nothing is coming up behind in that lane within 1.5 s plus 6 m, nothing ahead
in that lane is less than 3 s away, and the lane goes the same way and isn't reported
blocked. **An ACCEPT is never enough.** If something appears beside the car while it
moves, it stays in its lane.

**Why this protocol isn't for the last second.** An emergency, such as a car directly
ahead crashing, leaves well under a second. Messages cross in a few milliseconds, but
opening a gap physically takes seconds. So in an emergency each car acts on its own
sensors alone: braking, or the hard shoulder if its lidar shows it clear. The manoeuvre
protocol uses the seconds that Relay's early warning buys. A car hears "lane blocked 300 m
ahead" long before it can see anything, and can get out of that lane before it becomes the
next car standing in the fog.

## What an attacker can do, and what stops it

The results are medians over 3 runs on 8 QNX cars; see [results.md](results.md).

| Attack | Defence | Result |
|---|---|---|
| Forge a warning without the key | originator's tag | all dropped; 0 cars brake |
| Replay a recorded genuine warning | signed send time, 1 s limit | all dropped |
| Change the fields cars fill in (gaps, distance, sender) and re-send | hop tag | all dropped |
| Re-send a genuine beacon from elsewhere, to fake signal strength | a beacon counts once | ignored |
| A hacked car **with the key** lies: "stopped object ahead" | sense check, then ignore that sender | cars that can see the spot drop it; fewer cars stop |
| A hacked car **with the key** sends fake ACCEPTs to lane-change requests | own-lidar rule: ACCEPT never moves anyone | no effect; a naive "move on ACCEPT" design caused a side collision |
| Jam the radio | resend every 200 ms, several paths; each car's own lidar always works | half the messages lost: no change. All lost: the same as having no Relay, never worse |
| Extract the shared key from one car | none in this demo | production: per-vehicle certificates (IEEE 1609.2) and revocation |

## Timings

| What | Value |
|---|---|
| Beacons | 10 per second |
| Hazard resend | every 200 ms while it lasts |
| Freshness limit | 1 s |
| Duplicate memory | 10 s |
| Id change | every 60 s |
| Sense check | 0.5 s of clear view, within 80% of lidar range; liar ignored for 10 s |
| Manoeuvre | request every 200 ms, give up after 8 s, help lasts 1 s after the last request, speed change at most 4 m/s at 1 m/s² |
