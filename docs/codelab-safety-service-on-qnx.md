# Codelab: build a safety message service on QNX that a busy or broken app can't delay

**Time:** about 60 minutes. **You need:** one QNX 8.0 machine you can log in to as root, and
the QNX SDP 8.0 to build for it. The first codelab
([run a fleet of QNX 8.0 computers on an Apple Silicon Mac](codelab-qnx-fleet-on-apple-silicon.md))
gives you eight. A QNX 8.0 Raspberry Pi or any other QNX 8.0 target works too.

**You'll build:** `/dev/bus`, a small message service that safety programs and ordinary
apps share. It's the core of Relay, this project's car-to-car layer, cut down to about 120
lines. Step by step, you'll make sure that:

| Step | Threat | QNX feature that stops it |
|---|---|---|
| 1 | None | **Resource manager**: a service looks like a file. `echo` and `cat` work on it |
| 2 | A busy app delays a safety message | **Priority inheritance** through message passing |
| 3 | An ordinary app sends a safety message | **Custom abilities** (`procmgr_ability_create`) |
| 4 | An app raises its own priority above the safety programs | **`procnto -P`**: the kernel's ceiling for ordinary users |
| 5 | The service crashes | **Process isolation**, a 30-line guard, and core dumps off |
| 6 | "Prove it" | **Kernel event trace** (`tracelogger`, `traceprinter`) |

Every number below comes from a real run on a QNX 8.0 virtual machine with one CPU (car 8 of
our fleet). Yours will differ a little.

## Step 0: build and copy

The code is in [`codelab/safety-bus/`](../codelab/safety-bus):

| File | Lines | What it is |
|---|---|---|
| `busd.c` | 120 | the service: a resource manager at `/dev/bus` |
| `bus_send.c` | 75 | sends messages and times each `write()` |
| `noisy.c` | 45 | a badly behaved app: burns CPU at a priority you choose |
| `guard.c` | 30 | restarts a service that dies |
| `busd_priorities.py` | 35 | reads a kernel trace (step 6) |

```bash
source ~/qnx800/qnxsdp-env.sh
make -C codelab/safety-bus      # aarch64le; for x86_64 change -Vgcc_ntoaarch64le in the Makefile
```

Copy the four programs to the QNX machine (`/tmp/cl`) and log in as root. With the fleet
from the first codelab:

```bash
./fleet/fleet.sh up 1
./fleet/fleet.sh ssh 1 'mkdir -p /tmp/cl'
for f in busd bus_send noisy guard; do ./fleet/fleet.sh cp 1 codelab/safety-bus/$f /tmp/cl/; done
./fleet/fleet.sh ssh 1
```

On the QNX machine: `cd /tmp/cl; chmod 755 *`.

## Step 1: a service is a file (resource manager)

On QNX, a driver or a service is an ordinary process that takes over a path. Programs talk
to it with `open`, `read` and `write`, and the kernel turns each call into a **message** to
that process. Look at `main()` in `busd.c`:

```c
int chid = ChannelCreate(_NTO_CHF_DISCONNECT | _NTO_CHF_UNBLOCK);
dispatch_t *dpp = dispatch_create_channel(chid, DISPATCH_FLAG_NOLOCK);
iof.write = io_write;                          /* our handlers for write() and read() */
iof.read = io_read;
resmgr_attach(dpp, NULL, "/dev/bus", _FTYPE_ANY, 0, &cf, &iof, &attr);
```

Run it:

```
# ./busd &
busd: /dev/bus up, priority inheritance on, 1000 us of work per message
# echo "hello from the shell" > /dev/bus
# cat /dev/bus
hello from the shell
# ./bus_send -n 100
bus_send: 100 messages at priority 30: write() mean 1005 us, worst 1033 us
```

`io_write` spends 1 ms of CPU on each message, standing in for real work like checking a
signature. A `write()` takes 1.0 ms, as expected.

## Step 2: a busy app must not delay a safety message (priority inheritance)

`busd` runs at a low priority (10), so it doesn't take CPU time from anyone while it's idle.
The safety app (`bus_send`) runs at 30. Between them there's an app at 20 that's busy 90% of
the time: a map decompressor, say.

```
# ./noisy -t 4 & ./bus_send -p 30 -n 200 -i 10
noisy: asked for priority 20, got 20; busy 90 of every 100 ms for 4 s
bus_send: 200 messages at priority 30: write() mean 1004 us, worst 1025 us
```

**No delay at all.** When `bus_send` (30) sends its message, the kernel runs the busd thread
that receives it **at 30**, the sender's priority, for as long as it works on that message.
Then busd drops back to 10. That's priority inheritance through message passing. Nobody wrote
code for it: it's how QNX messages work.

Now switch it off. `busd -F` creates its channel with `_NTO_CHF_FIXED_PRIORITY`, so every
request is served at busd's own priority, 10:

```
# slay busd; ./busd -F &
# ./noisy -t 4 & ./bus_send -p 30 -n 200 -i 10
bus_send: 200 messages at priority 30: write() mean 17039 us, worst 90186 us
```

**90 ms**, ninety times worse. busd waits behind the priority-20 app, so the priority-30
sender waits too. This is *priority inversion*, the bug that froze the Mars Pathfinder lander
in 1997. In Relay, this one channel flag is experiment B: 78% of the car's control deadlines
missed and twice the crashes (see [results](results.md)).

## Step 3: only safety programs may send urgent messages (custom abilities)

A message starting with `!` is urgent. Anyone may send ordinary messages, but urgent ones
must come from a safety program. busd doesn't trust what the client says about itself; it
asks the kernel. At start-up it creates a **custom ability** that only root processes hold:

```c
urgent_ability = procmgr_ability_create("bus/urgent", PROCMGR_ADN_ROOT);
```

and on every urgent write it asks the kernel whether *this* client holds it:

```c
struct _client_able able = { .ability = urgent_ability };
iofunc_client_info_able(ctp, 0, &info, 0, &able, 1);
if (info->flags & _NTO_CI_UNABLE) return EPERM;
```

Try it as root, then as the ordinary user `qnxuser`:

```
# echo '!brake hard' > /dev/bus && cat /dev/bus
!brake hard
# on -u qnxuser sh -c "echo '!brake hard' > /dev/bus"; echo "exit status $?"
exit status 1
# on -u qnxuser sh -c "echo 'road is wet' > /dev/bus" && cat /dev/bus
road is wet
# on -u qnxuser ./bus_send -u -n 1 -p 10
bus_send: refused (Operation not permitted): this program lacks the ability "bus/urgent"
```

A car maker's app runs as an ordinary user. It can share data, but it can never send a
safety message, even if it's hacked. Relay does exactly this with the ability `relay/safety`.

## Step 4: an app must not outrank the safety programs (`procnto -P`)

Step 2 assumed the busy app runs **below** the safety app. What stops it from asking for a
higher priority? Try it:

```
# on -u qnxuser ./noisy -p 63 -t 1
noisy: asked for priority 63, got 63; busy 90 of every 100 ms for 1 s     (QNX default)
```

By default QNX lets ordinary users use priorities 1 to 63. That's above our safety app (30),
and above the network stack (21). We tested this in the car fleet: a car maker's app
spinning at 63 on each car, 0.6 s before a hazard in the fog. **All 8 cars crashed**,
because every car's driving program stopped for 8 seconds.

The fix is a kernel option: `procnto -P 21` sets the top of the ordinary users' range to 20.
Programs that need a higher priority need the `PROCMGR_AID_PRIORITY` ability, which by
default only root has. Put it on the `procnto` line of the image's build file and rebuild the
boot image:

```
[+keeplinked uid=0 gid=0 perms=0700 ] ... procnto-smp-instr -P 21 -mr -d 0777 -u 0777
```

```bash
mkifs -o output output/build/ifs.build output/ifs.bin    # in the mkqnximage folder
```

The fleet does this with [`env/set-app-priority-ceiling.sh`](../env/set-app-priority-ceiling.sh).
After a reboot:

```
# on -u qnxuser ./noisy -p 63 -t 1
noisy: asked for priority 63, got 20; busy 90 of every 100 ms for 1 s
```

The same fleet test, after this change and the two below: **1 crash**, the same as with no
faults at all.

Two more doors to close while you're here, both found by the same fleet test:
- **Device permissions.** Our car's control device was mode `0222`, so any user could drive
  the car. Give actuators and raw radios to root only (`0200`, `0600`):
  `iofunc_attr_init(&attr, S_IFCHR | 0200, ...)`.
- **A shared medium needs a rate limit.** QNX priorities don't reach the radio. One app on
  every car flooding ordinary messages filled the shared channel, and safety messages waited
  there behind them: 8 of 8 crashed. Relay now caps each car's non-safety traffic, which is
  what real car radios do (ETSI decentralized congestion control).

## Step 5: the service crashes (isolation and restart)

Each QNX service is its own process with its own memory. When busd dies, the kernel closes
its channel. Clients get an error at once and can reconnect; nothing else is affected.
`guard` restarts busd:

```c
posix_spawn(&pid, argv[1], NULL, NULL, &argv[1], environ);
waitpid(pid, &status, 0);              /* died? loop and start it again */
```

```
# ./guard ./busd &
# ./bus_send -n 200 -i 10 & sleep 1; slay -s SEGV busd
guard: ./busd died (signal 11), restarting
busd: /dev/bus up, priority inheritance on, 1000 us of work per message
bus_send: busd gone (Bad file descriptor)
bus_send: busd back after 12.0 ms
bus_send: 199 messages at priority 30: ...; 1 failed while busd was gone, reopened 1 times, longest gap 12.0 ms
```

**Back in 12 ms, one message lost.** (It's 12 ms because bus_send only tries every 10 ms.)

**Why `guard` turns core dumps off.** On a crash, QNX's `dumper` writes the process's memory
to a core file. Until that finishes, the dead process still holds its clients: they're
blocked, not failed. In our fleet, relayd's 8 MB dump froze every car's driving program for
about **300 ms**. With `RLIMIT_CORE` 0 (set in `guard`), the driving program waited at most
2.6 ms. For a safety service a fast restart is worth more than a full dump. In production,
start `dumper -b` to log only a backtrace.

**Why no thread of a safety service may sit below the apps.** A process is only gone when
**all** its threads have run to their end, and a thread that's waiting for the CPU can't
run. relayd once had a send-queue thread at priority 15. In our fleet test, a car maker's
app spun at 20 while relayd crashed. relayd's other threads were dead within microseconds,
but the priority-15 thread sat READY for 7.7 s, and the driving program waited on the
half-dead relayd the whole time. All 8 cars crashed. A kernel trace showed it at once:

```
relayd tid 1  THDEAD   priority 30
relayd tid 2  THDEAD   priority 45
relayd tid 3  THDEAD   priority 25
relayd tid 4  THREADY  priority 15     <- can't finish dying: the app at 20 has the CPU
driver tid 1  THSEND   priority 30     <- waiting on relayd
```

The rules we took from it:
- Every thread of a safety service runs above the apps' band (relayd: 21 and up).
- Only the high-priority threads take signals (`pthread_sigmask` in the others).
- Clients put a kernel timeout on the send phase (`TimerTimeout(..., _NTO_TIMEOUT_SEND, ...)`),
  so they never wait for a server that can't even take their message.

busd is single-threaded and sits at 10 on purpose, to show inheritance in step 2. Give it a
base priority of 21 in a real system.

## Step 6: prove it (kernel event trace)

The numbers in step 2 strongly suggest inheritance. The kernel trace shows it directly.
Record one second with step 2 running:

```
# ./busd & tracelogger -w -s 1 -f /dev/shmem/bus.kev & sleep 0.2; ./noisy -t 1 & ./bus_send -p 30 -n 50 -i 10
```

Copy `/dev/shmem/bus.kev` to your computer and decode it:

```bash
traceprinter -f bus.kev > bus.txt
python3 codelab/safety-bus/busd_priorities.py bus.txt
```

```
busd (pid 3416084) started running:
  at priority  30: 80 times
```

busd's own priority is 10, yet **every one of the 80 times** it ran, it ran at 30, the
priority of the app it was serving. Repeat with `busd -F`:

```
busd (pid 3747860) started running:
  at priority  10: 26 times
```

The raw lines look like this (`THRUNNING`: the kernel gave this thread the CPU):

```
t:0x41a140c7f CPU:00 THREAD :THRUNNING pid:3416084 tid:1 priority:30 policy:2
```

## What you've built, and where it goes next

Every Relay car runs the same design:

| In this codelab | In Relay (`car/src/`) |
|---|---|
| `busd`, `/dev/bus` | `relayd`, `/dev/relay`: urgency queues, signing, passing messages on from car to car |
| ability `bus/urgent` | ability `relay/safety` |
| `noisy` | Maker A's app (`maker_a -b 400:500`) and `relay_chaos` (crash everything) |
| `guard` | `relay_guard` (also backs off if relayd keeps dying) |
| `bus_send` reconnecting | `librelay`: reconnects by itself, apps never notice |
| `busd_priorities.py` | `tools/trace_report.py`: also shows who had the CPU while a thread waited |

The fleet experiments that measure all of this on 8 QNX-enabled cars are in [results](results.md).

## Troubleshooting

- **`resmgr_attach: Permission denied`:** run busd as root (taking over a path needs the
  `PATHSPACE` ability).
- **`noisy -p 63` hangs your SSH session on a stock image:** that's step 4's point. It ends
  after `-t` seconds. Keep `-t` short.
- **The step 2 numbers are the same with `-F`:** your machine has several CPUs, so noisy and
  busd don't compete. Run them on one CPU:
  `on -C 0 ./busd -F &`, `on -C 0 ./noisy &`, `on -C 0 ./bus_send`.
- **`tracelogger: ... Resource busy`:** another trace is running: `slay tracelogger`.
