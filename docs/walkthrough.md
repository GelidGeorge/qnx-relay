# Relay, explained from the top

A guided tour of what this project is, what each part does, which QNX feature it relies on,
where the code is, and the measurement that proves it. Read it top to bottom once; after
that, each section stands alone.

## 1. One sentence

Relay is a message layer for QNX devices. A developer's app on one QNX computer exchanges
messages with apps on other QNX computers nearby, and a safety message is never delayed by
another app. We proved it on eight QNX 8.0 cars driving in fog.

## 2. The idea behind QNX that everything here uses

QNX is a **microkernel**. The kernel itself is small: it schedules threads and passes
messages between them. Everything else is an ordinary program in its own memory: the
driver for a sensor, the radio, our message layer, each app.

Three consequences, and the project is built on all three:

| What the microkernel gives | What we did with it | Section |
|---|---|---|
| Programs talk by sending messages, and the receiver runs at the sender's priority | A safety app's message is handled at the safety app's priority | 4 |
| Every program has its own memory | A crashing app cannot damage the message layer, and the layer itself can be restarted | 6 |
| The kernel checks permissions on every message | Only safety apps may send safety messages | 5 |

## 3. The parts, and how a message travels

On every car (each is one QNX 8.0 computer):

| Program | What it is | File |
|---|---|---|
| `carlink` | The car's hardware as QNX devices: `/dev/vehicle/*` (speed, lidar, controls) and `/dev/radio` | `car/src/carlink.c` |
| `relayd` | **Relay itself**, at `/dev/relay` | `car/src/relayd.c` (935 lines) |
| `librelay` | The four calls an app uses: open, subscribe, send, receive | `car/src/librelay.c`, `car/include/relay_api.h` |
| `driver` + ChainBreak | The safety app: brakes for warnings, sends its own | `car/src/driver.c`, `chainbreak.c` |
| `advisor` | A small neural network that scores risk, in its own process | `car/src/advisor.c` |
| `maker_a` | A stand-in for a car maker's app, used to make the car busy | `car/src/maker_a.c` |
| `relay_guard` | Restarts `relayd` if it dies | `car/src/relay_guard.c` |

A warning's journey:

1. The safety app on car 1 calls `relay_send(..., RELAY_SAFETY)`. This is a `write` to
   `/dev/relay`.
2. QNX turns the `write` into a message to `relayd`. The `relayd` thread that picks it up
   now runs at the safety app's priority (30).
3. `relayd` checks the app is allowed to send safety messages (`may_send_safety`,
   `relayd.c:719`), signs the message, and writes it to `/dev/radio` **inside that same
   call** (`io_write`, `relayd.c:732`).
4. On car 2, `relayd`'s radio thread (priority 45, `rx_thread`, `relayd.c:472`) receives
   it, checks the signature, drops it if it is a copy it has seen, works out where the
   sender is (`locate`, `relayd.c:395`), hands it to the apps that subscribed, and passes
   it on to car 3.
5. Car 2's safety app was blocked in `relay_recv`. It wakes up and brakes.

Ordinary and bulk messages do not take step 3's fast path. They wait in a queue served by
a lower-priority thread (`tx_thread`, priority 15, `relayd.c:287`).

## 4. Proof 1: a busy app cannot delay a safety message

**The QNX feature:** priority inheritance through message passing. When a priority-30 app
sends a message to a server, the server's thread is raised to 30 for that request.

**The code:** nothing special, which is the point. It is the default for a QNX resource
manager (`resmgr_attach`, `relayd.c:909`). The experiment that switches it off is one flag:
`_NTO_CHF_FIXED_PRIORITY` (`relayd.c:892`, option `relayd -I`).

**The test:** Maker A's app takes 79% of the processor at priority 20 on every car.

| | Safety warning leaves the car in | Control loop |
|---|---|---|
| QNX as designed | under 0.5 ms | no deadline missed |
| Inheritance switched off | up to 400 ms late | 78% of deadlines missed, 2 cars crash |

**Where to see it:** `./demo.sh busy`, and the kernel traces read by
`tools/trace_report.py`. Results: `docs/results.md`.

## 5. Proof 2: the kernel decides who may send a safety message

**The QNX feature:** abilities. A process can be given a named permission, and a server
can ask the kernel whether the caller holds it.

**The code:** `relayd` creates the ability `relay/safety`
(`procmgr_ability_create`, `relayd.c:885`) and checks it on every safety write
(`iofunc_client_info_able`, `relayd.c:724`).

**The test:** Maker A's app runs as an ordinary user and tries to send a safety message.
It is refused. This is one of the 35 checks in `fleet/conformance.sh`.

## 6. Proof 3: a failure stays where it happens

**The QNX feature:** separate processes with separate memory, and a kernel that can time
out a message pass.

**The code:** `relay_guard` restarts `relayd` at priority 40 (`relay_guard.c:39`).
`librelay` puts a kernel timeout on each call (`TimerTimeout`, `librelay.c:40` and `:101`),
so an app never waits forever on a dead server, and reconnects by itself.

**The test:** `relay_chaos` makes an app misbehave in six ways at once on every car, and
`relayd` is killed and crashed, 0.6 s before the danger.

| | Cars crashed (of 8) |
|---|---|
| Nothing wrong | 1 (the car that meets the truck) |
| Everything above going wrong | 1 |

`relayd` is back within milliseconds; apps reconnect in about 11 ms. The first time this
test ran, all 8 cars crashed. It found four holes; `README.md` lists them and the fixes.

## 7. Where each sender is, without GPS

**What it does:** every car sends a beacon ten times a second with its speed and the lidar
gap to the car ahead and behind. From those gaps, each car builds the order of the cars in
its lane and the distance to each one (`recompute_ahead`, `relayd.c:346`; `locate`,
`relayd.c:395`). So a warning arrives as "stopped object 140 m ahead of you, 3 cars
between", not as a map coordinate.

**Priority:** the sensing thread runs at 25 (`sense_thread`, `relayd.c:629`), above
ordinary apps (at most 20) and below the radio thread (45).

**What is not here:** the lidar readings come from the simulator, not from a real sensor,
and the speed and accuracy of this calculation have not been measured as a result of
their own.

## 8. Blocking instead of polling

Apps and `relayd` never loop asking "anything yet?". A reader is parked in the kernel and
woken when data arrives. In a resource manager this is a deferred reply: return
`_RESMGR_NOREPLY`, keep the caller's id, and call `MsgReply` later (`relayd.c:709-714`
and `:442`; `carlink.c:147-153`). The processor is idle between events, and a
reader starts work the moment its data exists.

## 9. The neural network, and why it is safe to have

`advisor` is a small network (5 inputs, 8 hidden, 1 output) trained on earlier runs to
score the risk of a crash in the next 3 s. It runs in its own process at low priority
(12). The driver asks it with `MsgSend` and a 2 ms kernel timeout (`decide.c:111-112`).
If the answer is late, the driver carries on with its rules. The network can only make a
car more careful, never less.

Measured: 9,975 answers, all inside 2 ms, worst 706 µs, with a busy app above it. With
inheritance off, 79% were late, and the cars still did not crash.

## 10. What is real and what is simulated

| Real | Simulated |
|---|---|
| QNX 8.0 on every car (eight QEMU virtual machines) | The road and the physics |
| All car software, in C, built with the QNX toolchain | Lidar readings in fog |
| Every timing number and kernel trace | The radio between cars (UDP through the host) |

## 11. Questions a judge may ask

- **Why not use the existing car radio standards?** Relay is not a radio standard. It is
  the layer inside the car's computer, between the apps and the radio. Its job is the part
  those standards leave to the operating system: the warning goes out on time when the
  computer is busy.
- **What would change on a real car?** `carlink` is replaced by real drivers presenting
  the same devices. Nothing above it changes.
- **Why QNX and not Linux?** The three proofs above each rest on a QNX mechanism: priority
  inheritance across message passing, kernel-checked abilities, and restartable servers.
  We did not run the same tests on Linux, so we make no measured claim about it.
- **Is it only for cars?** The message layer is general. The message types, the
  positioning and every test are for cars.
