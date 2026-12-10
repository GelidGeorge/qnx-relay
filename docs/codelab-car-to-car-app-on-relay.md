# Codelab: build a car-to-car app on Relay

**Time:** about 60 minutes. **You need:** five QNX 8.0 cars from the first codelab
([run a fleet of QNX 8.0 computers on an Apple Silicon Mac](codelab-qnx-fleet-on-apple-silicon.md)),
and the QNX SDP 8.0. The second codelab
([a safety message service on QNX](codelab-safety-service-on-qnx.md)) explains the QNX
features underneath; you don't need it to follow this one.

**You'll build:** `ask`, an app for the lead car of a queue. It asks the cars behind it to
**keep a distance**, **stop behind it**, or **follow it as a convoy**, and shows every car's
answer, grouped by car: who accepted, what each one is doing, who refused and why.

| Step | What you learn |
|---|---|
| 1 | Open Relay, send a request, collect the answers (`librelay`) |
| 2 | Where each answer comes from: Relay's position of the sender, from lidar, not GPS |
| 3 | A request the cars refuse, and why no answer is never a yes |
| 4 | The decision layer that answers: rules, and a small neural network as a separate QNX process |
| 5 | Why only root may send requests: QNX custom abilities |
| 6 | Go private: pair cars into a convoy group only they can read, with a radar of the members |

Every output below comes from a real run on our fleet of QNX 8.0 virtual machines (one CPU
each). Yours will differ a little: the radio drops 5% of frames, and the cars' radio ids are random.

## Step 0: build and copy

```bash
./fleet/fleet.sh up 5
./fleet/run.sh --deploy                       # builds car/ (relayd, librelay, the driving program) and copies it
source ~/qnx800/qnxsdp-env.sh
make -C codelab/relay-app                     # builds ask against car/build/aarch64le/librelay.a
./fleet/fleet.sh cp 1 codelab/relay-app/ask /tmp/relay/
./fleet/fleet.sh ssh 1 'chmod 755 /tmp/relay/ask'
```

The scenario is [`sim/scenarios/codelab_queue.json`](../sim/scenarios/codelab_queue.json):
four cars in one lane on a clear road. Car 1 leads at 50 km/h; cars 2-4 come up behind it at
60 km/h. Every car runs relayd and the driving program; car 1 also runs your app.

## Step 1: ask, and collect the answers

The whole protocol, from the app's side, is four calls ([`ask.c`](../codelab/relay-app/ask.c)):

```c
relay_t *r = relay_open();                                   /* talk to relayd at /dev/relay */
struct relay_request q = { 0 };
relay_request_send(r, &q, MNV_KEEP_GAP, lane, lane, 400, speed);   /* "keep 40 m", in dm */
struct relay_msg m;
while (relay_recv(r, &m, ms) > 0)                            /* QNX kernel timeout: no polling */
    relay_request_take(&q, &m);                              /* one row per answering car */
...
relay_request_done(r, &q, speed);                            /* end it */
```

`relay_request_send` picks a random nonce the first time and keeps it, so calling it again
repeats the same request. The request goes out as a SAFETY message and is passed on car to
car up to 8 times, so the last car in a long queue hears it too. Each car's answer carries
the same nonce; `relay_request_take` files it under the car that sent it, replacing that
car's earlier answer. So `q` always holds the latest word from each car, however many
times each one repeats itself.

Run it on car 1, starting 2 s into the run and asking for 10 s. Options go before the
request (QNX's `getopt` stops at the first plain argument):

```bash
APP_CAR=1 APP='./ask -w 2 -t 10 keep 40' ./fleet/run.sh sim/scenarios/codelab_queue.json cl-keep human+relay
grep -A4 '^asking\|^t=  [36]\.' runs/cl-keep/car1.log
```

```
asking: keep 40.0 m
t=  2.0 s  sent 1  answers from 0 cars: 0 accept, 0 reject
t=  3.0 s  sent 2  answers from 3 cars: 3 accept, 0 reject
    car 9538e1d1   24.9 m behind, 0 between  ACCEPT  keeping 40.0 m  (1 answers)
    car d7828ec9   59.1 m behind, 1 between  ACCEPT  keeping 40.0 m  (1 answers)
    car dfbe17d4   88.4 m behind, 2 between  ACCEPT  keeping 40.0 m  (1 answers)
...
t=  6.0 s  sent 5  answers from 3 cars: 3 accept, 0 reject
    car 9538e1d1   24.4 m behind, 0 between  ACCEPT  keeping 40.0 m  (2 answers)
...
done: sent DONE, the cars go back to their own driving
```

All three cars answered within a second, and the car three back heard you through the two
in between. They did what they said: the gaps were 20, 30 and 25 m when you asked, and 50,
55 and 51 m ten seconds later. (Each car opens its gap by slowing down, and the car behind
it has to slow a little more, so the last car briefly drops to 16 km/h. A real convoy
controller would smooth that out; this one only promises never to be closer than asked.)

## Step 2: where each answer comes from

The cars change their radio ids every 60 s for privacy, and they have no GPS here. So how
does `ask` know the car at 30 m answered first? relayd works it out from **lidar**: each car
says in its beacons how far its rear lidar sees to the car behind it, and the car behind
measures the same gap with its front lidar. Matching the two numbers chains the cars
together, front to back. Every message an app receives carries the result:

| Field of `struct relay_in` | Meaning |
|---|---|
| `where` | `RELAY_WHERE_AHEAD`, `BEHIND` or `UNKNOWN`, relative to this car |
| `dist_dm` | bumper to bumper, decimetres |
| `cars_between` | cars in between |

The cars behind use the same fields the other way round: a car answers only a request
whose `where` is `AHEAD` and whose lane is its own. A car in the other lane, or ahead of
you, stays silent. If fog hides the car ahead, the lidar chain breaks there: the cars
beyond it can't place you, so they don't answer, and their own lidar is all they go by.

## Step 3: a request the cars refuse

`follow` asks the cars to drive as a convoy at your speed. Claim a speed no car could stop
from within what its lidar sees, 40 m/s (144 km/h):

```bash
APP_CAR=1 APP='./ask -v 40 -w 2 -t 6 follow 15' ./fleet/run.sh sim/scenarios/codelab_queue.json cl-follow-fast human+relay
```

```
t=  4.0 s  sent 3  answers from 3 cars: 0 accept, 3 reject
    car 30530e2d   24.9 m behind, 0 between  REJECT  too fast to stop in what it sees  (1 answers)
    car 5deb8439   59.1 m behind, 1 between  REJECT  too fast to stop in what it sees  (1 answers)
    car 78da4314   88.4 m behind, 2 between  REJECT  too fast to stop in what it sees  (1 answers)
```

Every car refuses, with the reason. Now ask at the lead car's real speed, 13.9 m/s:

```bash
APP_CAR=1 APP='./ask -v 13.9 -w 2 -t 6 follow 15' ./fleet/run.sh sim/scenarios/codelab_queue.json cl-follow human+relay
```

```
t=  4.0 s  sent 3  answers from 3 cars: 3 accept, 0 reject
    car 3449155a   23.2 m behind, 0 between  ACCEPT  keeping 28.4 m  (2 answers)
    car 2be71b6a   56.6 m behind, 1 between  ACCEPT  keeping 31.0 m  (2 answers)
    car 0c85cced   86.0 m behind, 2 between  ACCEPT  keeping 29.9 m  (2 answers)
```

You asked for 15 m. Every car answered with about 30 m: the closest it can follow from at
these speeds. Accepting doesn't mean doing exactly what was asked.

Two rules hold whatever you send:

- **A request can only make a car more careful.** A car keeps the larger of the gap you ask
  for and its own minimum (speed x (reaction time + 0.6 s) + 3 m). FOLLOW never raises its
  speed above what it would drive anyway. STOP picks a point short of yours, leaving a slot
  for every car in between.
- **No answer is never a yes.** An old car without Relay can't answer. `ask` has no row
  for it, and `relay_request_count` counts only real answers. Your app must plan for the
  cars it didn't hear from, as the driving program does: it relies on its own lidar.

## Step 4: who decides: rules, and a small neural network

The answers come from the decision layer of each car's driving program
([`car/src/decide.c`](../car/src/decide.c)), in two parts:

| Part | Where it runs | What it does |
|---|---|---|
| **Rules** | inside the driving program | Hard limits from the car's own sensors. Final say. |
| **Risk advisor** | `advisor`, its own QNX process, at low priority | A 5-8-1 neural network trained on earlier fleet runs ([`tools/train_advisor.py`](../tools/train_advisor.py)). Scores the risk of a crash within 3 s, and the fastest speed it rates safe. |

The driving program asks the advisor ten times a second with QNX message passing:

```c
coid = name_open("relay-advisor", 0);                         /* find the advisor by name */
TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &timeout_2ms, NULL);
MsgSend(coid, &msg, sizeof msg, &reply, sizeof reply);        /* blocks at most 2 ms */
```

Three QNX features make this safe to put next to the driving code:

- **Separate process.** A crash or a bug in the model can't corrupt the driving program's
  memory.
- **Kernel timeout** (`TimerTimeout`). If the advisor doesn't answer in 2 ms, `MsgSend`
  returns `ETIMEDOUT` and the rules decide alone.
- **Priority inheritance.** The advisor runs at priority 12, below every app. While it
  serves the driving program's message, the QNX kernel runs it at the driver's priority 30,
  so no app in between can delay the answer.

And the rule between the two parts: **the advisor can only make the car more careful.** It
can widen a gap (the gap kept is multiplied by 1 + risk), lower the speed, or refuse a
convoy (REJECT RISK, above 0.7). It can never shorten a gap or raise a speed. So a wrong
model, or a missing one, costs time and never safety. Try it: run step 3 again with the
advisor on (`DRIVER_OPTS=-A`), then kill it mid-run on car 2
(`./fleet/fleet.sh ssh 2 'slay advisor'`). The answers keep coming; the driver's report at
the end says how many questions went unanswered.

In our run, car 2's advisor was killed about 7 s in. Car 2 went on answering on its rules
alone, and its report says so:

```
car 2: decide: risk advisor asked 81 times, answered in time 80, late 0; round trip mean 17 us, worst 34 us
car 3: decide: risk advisor asked 290 times, answered in time 290, late 0; round trip mean 16 us, worst 51 us
```

To see priority inheritance at work, make every car busy. Maker A's app burns the CPU for
400 ms of every 500 ms at priority 20, above the advisor's 12. Then run it again with
inheritance off (`advisor -I`: the advisor drops back to its own priority on every request):

```bash
DRIVER_OPTS=-A MAKER_OPTS="-b 400:500" ./fleet/run.sh sim/scenarios/convoy.json busy human+relay
DRIVER_OPTS=-A MAKER_OPTS="-b 400:500" ADVISOR_OPTS=-I ./fleet/run.sh sim/scenarios/convoy.json busy-noinh human+relay
grep -h 'risk advisor asked' runs/busy*/car2.log
```

```
inheritance on:   asked 344 times, answered in time 344, late 0;   round trip mean 7 us, worst 78 us
inheritance off:  asked 344 times, answered in time 72,  late 272; round trip mean 2124 us, worst 10101 us
```

Same CPU, same busy app, same model. With inheritance, every answer arrived in time.
Without it, four in five came after the 2 ms deadline, and the car drove on its rules alone
(no crash either way: that's the point of "the advisor can only add caution").

## Step 5: why `ask` runs as root

Requests are SAFETY messages: relayd sends them at once, inside your `write`, and every car
passes them on immediately. relayd lets a process send SAFETY only if it holds the QNX
custom ability `relay/safety`, which it creates for root only (`procmgr_ability_create`).
Run `ask` as an ordinary user and see:

```bash
APP_CAR=1 APP='on -u qnxuser ./ask -w 2 -t 2 keep 40' ./fleet/run.sh sim/scenarios/codelab_queue.json cl-eperm human+relay
```

```
asking: keep 40.0 m
ask: send: Operation not permitted
```

relayd's report for that run counts them: `safety refused 3`.

A car maker's app (an infotainment app, say) runs as an ordinary user, so it can share data
over Relay but can never tell other cars to stop.

## Step 6: go private (pairing, convoy groups, radar)

Everything so far was a broadcast: any car in range can read a request and its answers.
Some things are only for your own convoy: where you're stopping for fuel, who is in it.
`relay_group` ([`car/include/relay_group.h`](../car/include/relay_group.h)) gives cars that
know the same **code** a private link on the same radio:

```c
relay_group_t *g = relay_group_open(r, code, "trailer");
relay_group_tick(g, now, speed, lane, 0);                    /* a few times a second */
relay_group_send(g, RELAY_GM_APP, "fuel stop at the next services", 30);
if (relay_group_take(g, &m, now, &kind, data, &len, &from) == 2) ...   /* a private message */
int n = relay_group_radar(g, now, rows);                     /* where the members are */
```

The scenario [`private_convoy.json`](../sim/scenarios/private_convoy.json) has five cars in
a lane. Cars 1, 2, 4 and 5 run the example app [`convoy`](../car/src/convoy.c) with the
same code; car 3, in the middle of them, runs it with a different code. The lead car sends
two private orders.

```bash
./fleet/fleet.sh up 5
RELAY_OPTS="-k /tmp/relay/fleet.key" ./fleet/run.sh sim/scenarios/private_convoy.json private human+relay
grep -h '^convoy' runs/private/car*.log
```

The trailer's radar (car 4), from its own log:

```
convoy trailer: t=16 s radar, 3 members
convoy trailer:     last          32.0 m behind, 0 between       52 km/h  lane 0  heard 0.4 s ago
convoy trailer:     van           62.9 m ahead , 1 between       52 km/h  lane 0  heard 0.1 s ago
convoy trailer:     lead          83.6 m ahead , 2 between       50 km/h  lane 0  heard 0.3 s ago
```

Nobody sent a position. Each member privately shares its name, speed and lane once a
second; *where* it is comes from Relay's lidar positioning of that message (step 2). The
orders, and who read them:

```
convoy lead: t=6.0 s private order 1 to the group: "fuel stop at the next services"
convoy van: t=6.0 s private order from lead: "fuel stop at the next services"
convoy lead: order 1 "fuel stop at the next services" acknowledged by 3: trailer, last, van
```

And car 3, the stranger between them. Its relayd passed the convoy's messages on, and its
app saw every one of them:

```
convoy stranger: 0 members found; private messages seen 398, opened 0, ...
```

How it works, in three message kinds: each car announces a fresh X25519 public key with a
tag that proves it knows the code (HELLO); each pair of members derives a key from the two
public keys and the code; each member hands its own random AES-256 sending key to the
others under those pair keys (KEY); private messages go out once, under the sender's key
(DATA, AES-256-GCM). A private message carries no member or group id, and a counter makes
a recorded copy useless. `convoy -T` on a QNX-enabled car runs the library's self-test:

```
  two cars with the same code find each other                                ok
  a private message arrives, decrypted, at the other member                  ok
  a car with another code opens nothing (and joins nobody)                   ok
  the message on the air doesn't contain its text                            ok
  the same message replayed is dropped                                       ok
  a message changed by one bit is dropped                                    ok
  two messages that overtake each other both arrive, each once               ok
  the same text sent twice looks different on the air                        ok
  a car that joins later is found by every member                            ok
  a sealed group stops announcing itself, and still talks                    ok
```

Two things to know. The code must be long and random (`convoy -g` makes one): a short PIN
could be guessed by a car that is there while the group forms. And `convoy` runs as an
ordinary user (`on -u qnxuser`): private messages are NORMAL urgency, so a private group
can never send a safety message or delay one (step 5).

## What you've built, and where it goes next

| In this codelab | In Relay |
|---|---|
| `ask keep / stop / follow` | the lead car's request plan, `driver -Q "2:follow:20,12:keep:40,22:stop:90"` ([`sim/scenarios/convoy.json`](../sim/scenarios/convoy.json)) |
| the rows `ask` prints | the replay page's event list: "cars 2-7 accept car 1's FOLLOW ME: keeping 33 m" |
| the answering cars | `car/src/manoeuvre.c` (receive, answer) and `car/src/decide.c` (decide) |
| `convoy` | `car/src/relay_group.c`: private groups, in `librelay.a` |

The full message rules are in [relay-protocol.md](relay-protocol.md), and the API in the
[developer guide](relay-developer-guide.md).

## Troubleshooting

- **`ask: relay_open (is relayd running?)`:** the car isn't running Relay. Use the model
  `human+relay` (or `aeb+relay`), not `human`.
- **No answers at all:** check the cars are in your lane (`-l LANE`, default 0) and behind
  you, with uneven gaps. A request from an unknown position gets no answers.
- **`ask: send: Operation not permitted`:** you ran it as an ordinary user (step 5).
