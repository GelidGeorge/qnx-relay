# Submission kit: video script and Devpost text

Category: **Automotive & Mobility**. Bonus entries: **Best Codelab / Tutorial**
(main: docs/codelab-safety-service-on-qnx.md, a safety service a busy or broken app can't
delay; part one: docs/codelab-qnx-fleet-on-apple-silicon.md) and **Best use of
QNX-specific Technologies**.

Video rules: under 3 minutes, public on YouTube, no copyrighted music, no third-party
logos or trademarks on screen. Use plain screen recordings of our own terminal and replay
page; no music or royalty-free music you have rights to; voice-over in your own voice.

## Video script (target 2:50)

| Time | On screen | Voice-over |
|---|---|---|
| 0:00–0:12 | 3D replay (`viz/3d.html`, `./demo.sh replay` prints the link), "Without Relay" view only, chase camera behind car 5, fog on, press Play: the truck appears out of the fog too late and the cars pile in | "Dense fog. Eight cars at 80 kilometres an hour. One stalled truck. Every winter, this is how pile-ups happen on north Indian expressways." |
| 0:12–0:30 | Same panel, pause on 8 of 8 crashed; then a title card: "A warning that arrives late saves nobody." | "India has proposed making car-to-car radios mandatory in new vehicles. But a radio is only half the answer. In a real car, the software that sends a warning shares the computer with maps, music and every car maker's own apps. If the warning is late, it is useless. That is a real-time problem." |
| 0:30–0:55 | Editor: `car/include/relay_api.h` snippet (relay_open / relay_send / relay_recv), then `docs/relay-developer-guide.md` registry table | "So I built Relay: an open car-to-car communication layer for QNX. Any car maker's app opens /dev/relay, sends and receives messages, and Relay passes them car to car, signs them, and tells each car where the sender is, without GPS." |
| 0:55–1:10 | Simple diagram: two cars, front lidar of car 2 and rear lidar of car 1 measuring the same gap | "Each car beacons the gap it measures ahead and behind. The car in front sees the same gap with its rear lidar that I see with my front lidar. Matching those numbers tells every car exactly who is ahead, and how far, down the whole line." |
| 1:10–1:35 | Terminal: `./demo.sh` — 8 QEMU consoles/`fleet up in 12 s`, a `pidin` on a car showing relayd, carlink, driver, then the replay page with both panels: 8 crashed vs 1 | "Every car here is a real QNX 8.0 computer, eight of them on one laptop. The car that sees the truck warns the cars behind. The message reaches the back in milliseconds, hop by hop, and each car brakes to its own slot in the queue. Eight crashes become one." |
| 1:35–2:15 | Terminal: `./demo.sh busy` output: trace reports side by side, highlight "priority 30" vs "priority 10", "never held up" vs "400 ms" | "Now make the cars busy. A car maker's app takes 80 percent of every CPU and floods the radio. With QNX, Relay serves the safety app at the safety app's priority — priority inheritance through message passing. The kernel trace shows the safety app was never held up. Change one channel flag to turn inheritance off, and the same trace shows 400 milliseconds of waiting, with the car's control loop frozen. Then I crash everything at once on every car: Relay is killed and crashes, and a car maker's app hogs the CPU, grabs memory, tries the car's controls and floods the radio. Still one crash. That test found four holes in a stock setup, each closed with a QNX tool: a kernel priority cap, device permissions, thread priorities and a message-send timeout." |
| 2:15–2:28 | 3D replay of the overtaking recordings (`./demo.sh replay-overtake`), chase camera behind car 2, from 0.5 s: top, car 2 pulls out and headlights come out of the fog; bottom, blue rings, car 2 waits, then passes | "Overtaking in fog: the driver sees only 35 metres of the oncoming lane. Before pulling out, the car asks that lane through Relay. Oncoming cars answer: I'm here. It waits, then passes. Four crashes become none." |
| 2:28–2:40 | Terminal: `relay_selftest -r` output "send works again 11 ms after relayd was killed"; then security run: "bad signatures dropped 20" | "If Relay crashes, it restarts and apps reconnect in 11 milliseconds. And forged warnings are dropped by Relay's signing." |
| 2:40–2:50 | README results table, repo URL, codelab title | "Relay, ChainBreak, and a codelab for running a QNX fleet at full speed on a laptop. All open source. Thank you." |

Recording tips: keep the Mac otherwise idle; run `./demo.sh` once beforehand so the
image and builds are warm; record the replay at 1440 px wide or more; use 0.5× playback
for the warning ripple. In the 3D view, keys C / D / O switch chase, driver's seat and
overview, 1–8 pick the car to follow, F toggles fog, B shows beacons; add `&t=SECONDS&car=N&cam=drone`
to the URL to open on a given moment.

## Devpost description (paste and adjust)

### Inspiration
Fog pile-ups on north Indian expressways, and India's August 2026 draft rule for
vehicle-to-vehicle radios. The radio is coming; what decides whether it saves lives is
whether a warning still goes out on time when the car's computer is busy with everything
else. That is exactly what QNX promises: not just that code runs, but when.

### What it does
- **Relay**: an open car-to-car message layer for QNX 8.0, at `/dev/relay`, with a C
  library (`librelay`), a message registry with ranges for car makers, urgency levels
  (safety / normal / bulk), multi-hop relaying with duplicate suppression, rotating ids
  for privacy, message signing, and GPS-free positioning: every received message says how
  many cars ahead the sender is and how far, worked out by matching lidar gaps measured
  from both ends. Only safety apps may send safety messages: a QNX custom ability
  (`relay/safety`) checked by the kernel; car-maker apps run as ordinary users and are refused.
  Signed send times stop recorded warnings being replayed.
- **ChainBreak**: the safety app. A car whose lidar sees danger warns the cars behind;
  each brakes to its own slot in the queue.
- **Maker A**: an example car-maker app sharing road-grip reports, which can also hog the
  CPU and flood the radio to prove it can never delay safety.
- **A fleet of 8 QNX 8.0 computers on one laptop** (Apple Hypervisor, patched QEMU), a
  world simulator (lidar in fog, shared radio channel), a replay page, and a QNX
  kernel-trace report.

### Results
8 of 8 cars crash without Relay; 1 of 8 with it, also when the radio reaches only two
cars, and also when a car maker's app hogs every CPU. Turning off priority inheritance
froze control loops for up to 400 ms and caused 2 crashes (kernel-trace proven). Crashing everything at
once on every car (relayd killed and crashed, a car maker's app hogging the CPU, crashing, grabbing memory,
trying the controls and flooding the radio) still gives 1 crash; that test found four holes, all fixed. A
35-check protocol conformance test passes 35 of 35. Relay restarts after a crash with apps reconnecting in
~11 ms. Crash site on a two-way road: 8 crashes without Relay, 1 with it (a tailgater takes
the hard shoulder; oncoming cars slow for debris in their lane). Forged warnings: 6–7
cars brake hard without signing, 0 with it. Replayed genuine
warnings: 4–6 cars brake hard without signing, 0 with it.

### How I built it
C on QNX 8.0 with the SDP 8.0 toolchain (`qcc`, GCC 12.2): resource managers, message
passing with priority inheritance, pulses, `TimerTimeout`, `SCHED_FIFO` priorities,
process supervision, QNX abilities (`procmgr_ability_create`, `iofunc_client_info_able`),
OpenSSL `libcrypto`, `tracelogger`. Host side in standard-library
Python. QNX runs in QEMU aarch64 virtual machines; I patched QEMU (GPL-2.0, local only) so
QNX boots under Apple's Hypervisor at full speed instead of software emulation.

### Challenges
- QNX would not boot under the Mac's hypervisor: four separate causes (interrupt
  controller feature bit, store-with-writeback emulation, Apple's in-kernel interrupt
  controller, 1 ms timer lateness).
- Telling "who is ahead" without GPS: identical spacing makes the car behind look like the
  car ahead. Real traffic gaps differ, and two cars measuring the same gap agree to centimetres.
- 64-bit receive ids in QNX 8 and unblock pulses carrying the waiting client's id.
- Separating QNX delays from host delays: the kernel trace shows whether a late thread was
  waiting for the CPU inside QNX or waiting for data from outside.

### What's next
Real vehicle-to-vehicle radio drivers behind `/dev/radio`, per-vehicle certificates
(IEEE 1609.2), multi-lane ordering, and running ChainBreak against recorded real-world
lidar.

### Evidence of QNX use
See the "Evidence of QNX use" table in README.md: file and function for every QNX feature used.

### Build and run
QNX SDP 8.0 (QNX OS 8.0.0); target QEMU `virt` aarch64le (`mkqnximage --type=qemu`);
toolchain `qcc -Vgcc_ntoaarch64le` (GCC 12.2). Instructions: README.md → "Try it".
