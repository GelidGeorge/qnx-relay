/* Video 1: one drive through fog, and how Relay and QNX make it safe. Scene lengths follow the
 * narration (tools/make_video.mjs measures each scene's audio and writes v1.timeline.json).
 * Every replay is the bundled recording of sim/scenarios/journey.json (viz/sample/journey-*),
 * and every number is from that run or from docs/results.md. */
window.FILM = {
  title: "Relay: one drive through fog",
  short: "Relay",
  scenes: [
    /* hook: the drive without Relay, the head-on crash at 7.05 s and the pile-up behind it */
    { kind: "replay", chip: "the hook", runs: [{ run: "journey-without", label: "Without Relay" }], car: 5, cam: "chase", t0: 3.4, t1: 9.6, pad: 1.0, flat: true,
      cuts: [{ at: 0.62, cam: "drone" }],
      say: "Twelve cars. One foggy road. Each driver sees thirty-five metres: at eighty kilometres an hour, that is under two seconds. Without Relay, ten of these cars never finish the drive." },

    /* setup: what Relay is */
    { kind: "card", chip: "the idea", kicker: "QNX Global Hackathon · Automotive and Mobility", title: "Relay",
      lead: "Cars can't see through fog. They can talk through it.",
      points: [{ t: "A <b>service and a library</b> for QNX-enabled cars, open for any car maker to build on.", at: 0.25 },
               { t: "The first car that knows of danger <b>warns every car behind it</b>, in milliseconds.", at: 0.42 },
               { t: "Every car, from any maker, decides for itself what to do.", at: 0.58 },
               { t: "<b>A late warning saves nobody.</b> That is a real-time problem.", at: 0.74 }],
      say: "This is Relay. Cars can't see through fog, but they can talk through it. Relay is a service and a library for QNX-enabled cars: a car that knows of danger warns the cars behind, and says when it's over. A late warning saves nobody, so this is a job for QNX." },

    /* setup: the drive from above */
    { kind: "replay", chip: "the drive", runs: [{ run: "journey-with", label: "With Relay" }], car: 5, cam: "drone", t0: 0.0, t1: 3.0, pad: 1.0, flat: true,
      whyAt: 0.3, whyHead: "On this road",
      why: "Two cars want to <b>overtake</b> in fog. A truck leads a <b>convoy</b>. A <b>pothole</b> hides under water. A <b>broken-down car</b> blocks a lane. A <b>cow</b> stands in the road. Three cars run a <b>busy app</b>, and at 9 s <b>every fault</b> hits one car.",
      say: "Here is the drive. Overtaking, a convoy, a pothole, a broken-down car, a cow, and at nine seconds we break one car on purpose." },

    /* overtaking: car 11 pulls out at 1.75 s without Relay and meets car 5 head-on at 7.05 s */
    { kind: "replay", chip: "overtaking", runs: [{ run: "journey-without", label: "Without Relay" }, { run: "journey-with", label: "With Relay" }], car: 11, cam: "chase",
      t0: 1.4, t1: 7.6, pad: 1.0, flat: true, whyAt: 0.5, whyHead: "What changed",
      why: "<b>The oncoming lane answers.</b> Relay tells car 11 a car is coming in that lane, so it never pulls out.",
      say: "Without Relay, car eleven pulls out and meets car five head-on, at a combined hundred and sixty-two kilometres an hour. With Relay, the oncoming lane answers first: taken. So it waits. Patience, now a safety feature." },

    /* convoy: from the cars' own logs of the same run */
    { kind: "term", chip: "the convoy", title: "the cars' own logs · runs/clear1-journey-with (shortened)", revealBy: 0.7,
      text: ["car 2  van:      t=3.0 s FOLLOW ME 20 m: REJECT, too fast for what my lidar sees",
             "car 3  stranger: t=3.0 s FOLLOW ME 20 m: REJECT, too fast for what my lidar sees",
             "car 2  van:      t=6.0 s KEEP DISTANCE 30 m: ACCEPT, keeping 30 m",
             "car 3  stranger: t=6.0 s KEEP DISTANCE 30 m: ACCEPT, keeping 30 m",
             "car 2  van:      t=24.2 s STOP 25 m: ACCEPT, stopping in 51 m",
             "car 1  truck:    STOP 60 m (58 times): 7 accept, 0 reject",
             "",
             "car 1  truck:    t=8.0 s private order 1 to the group: \"fuel stop at the next services\"",
             "car 2  van:      t=8.0 s private order from truck: \"fuel stop at the next services\"",
             "car 4  trailer:  t=8.1 s private order from truck: \"fuel stop at the next services\"",
             "car 3  stranger: private messages seen 300, opened 0; orders read 0"],
      hl: ["REJECT", "ACCEPT, keeping 30 m", "7 accept", "opened 0", "orders read 0"],
      say: "The truck asks the cars behind to follow it. Each car checks its own lidar and says no thanks: peer pressure doesn't work on software. Keep thirty metres? Yes. Stop with me? Yes. And the stranger in the middle passes on the group's private order without reading a word." },

    /* pothole and the broken-down car */
    { kind: "replay", chip: "pothole and breakdown", runs: [{ run: "journey-without", label: "Without Relay" }, { run: "journey-with", label: "With Relay" }], car: 5, cam: "chase",
      t0: 0.2, t1: 7.0, pad: 1.0, flat: true, whyAt: 0.45, whyHead: "What changed",
      why: "<b>One car feels the pothole, every car hears about it.</b> The broken-down car says so by radio, and the cars move into the busy outer lane.",
      say: "The first car finds the pothole the hard way, and every car behind slows to thirty. A broken-down car calls out by radio, and the cars behind change lane." },

    /* the all clear: car 10 stops for a cow at about 18 s, says all clear at 19.4 s; cars 11 and 12 drive on */
    { kind: "replay", chip: "the all clear", runs: [{ run: "journey-with", label: "With Relay" }], car: 11, cam: "chase",
      t0: 15.0, t1: 26.0, pad: 1.0, flat: true, whyAt: 0.5, whyHead: "All clear",
      why: "<b>A warning says when it starts, and when it is over.</b> Car 10 said all clear at 19.4 s; only the car that warned can end its warning.",
      say: "Then, a cow. Car ten stops and warns the cars behind. When the cow walks off, car ten says all clear, and everyone moooves on. Only the car that warned can call it off." },

    /* how: one car */
    { kind: "diagram", name: "arch", chip: "inside one car",
      say: "Inside one car, relayd is a QNX resource manager. Apps open slash dev slash relay like a file, and every write becomes a QNX message, served at the sender's priority. Safety first; small talk waits." },

    { kind: "code", chip: "relayd.c", file: "car/src/relayd.c", find: "safety_ability = procmgr_ability_create", offset: -1, lines: 15, wrap: 84, skip: [2, 3, 4, 5, 6, 17, 18, 19, 20, 21, 22, 23, 24], title: "A service that looks like a file",
      hl: [{ at: 0.05, match: ["resmgr_attach(dpp"], note: "<b>resmgr_attach</b> takes over the path /dev/relay. Apps use open, read and write; the kernel turns each call into a message." },
           { at: 0.4, match: ["ChannelCreate(chflags)", "_NTO_CHF_FIXED_PRIORITY"], note: "The channel keeps QNX <b>priority inheritance</b>: relayd serves each request at the caller's priority. The -I switch turns it off, for the experiment." },
           { at: 0.72, match: ["procmgr_ability_create"], note: "A <b>custom ability</b>, relay/safety, for root only. The kernel decides who may send a safety message." }],
      say: "Three QNX calls do the heavy lifting: resource manager attach, priority inheritance, and a custom ability, so the kernel decides who may send a safety message." },

    { kind: "term", chip: "why QNX", title: "tools/trace_report.py · QNX kernel trace of car 1, an app burning 79% of the CPU", revealBy: 0.55,
      text: ["# A: QNX as designed",
             "  relayd's request thread ran at: priority 12: 347x, priority 30: 874x, priority 45: 139x",
             "  longest wait for the CPU by that thread: 0.066 ms",
             "  driver held up inside QNX by relayd waiting for the CPU: 0",
             "",
             "# B: one setting changed, priority inheritance off",
             "  relayd's request thread ran at: priority 10: 887x",
             "  longest wait for the CPU by that thread: 400.09 ms (CPU held by maker_a/maker_a-busy)",
             "  driver held up inside QNX by relayd waiting for the CPU: 16",
             "",
             "# a truck with no radio, crashes over 3 runs:   A: 1, 1, 1     B: 2, 2, 2     deadlines missed in B: 78%"],
      hl: ["0.066 ms", "400.09 ms", "priority 30: 874x", "priority 10: 887x"],
      say: "Why QNX? An app burns eighty percent of the processor. With priority inheritance, relayd waits sixty-six microseconds at most. Turn that one setting off: four hundred milliseconds, and one more crash." },

    /* every fault on car 6 at 9 s, from the same run's log */
    { kind: "term", chip: "break everything", title: "car 6 · runs/clear1-journey-with · every fault at 9 s", revealBy: 0.6,
      text: ["chaos: kill: relayd killed; relay_guard restarted it",
             "chaos: kill: new relayd after 4.5 ms",
             "chaos: segv: relayd crashed (SIGSEGV); relay_guard restarted it",
             "chaos: segv: new relayd after 14.2 ms",
             "chaos: hog: car maker's app asked for priority 63, the kernel gave it 20",
             "chaos: control: car maker's app could not open the car's controls (Permission denied)",
             "chaos: memory: car maker's app got 61 MB, then the kernel refused more (limit 64 MB)",
             "[sim] cars crashed: 0 of 12"],
      hl: ["4.5 ms", "14.2 ms", "the kernel gave it 20", "Permission denied", "0 of 12"],
      say: "Then we break car six. Relayd is killed: back in four milliseconds. Crashed: back in fourteen. An app grabs for top priority and gets twenty. Have you tried turning it off and on again? QNX did, before you could blink." },

    { kind: "term", chip: "running on QNX 8.0", title: "the host · output from the running fleet, 7 Dec 2026 (five commands, shortened)", revealBy: 0.62, head: "Where to look",
      text: ['$ docker ps --format "{{.Names}}  {{.Image}}  {{.Status}}"',
             "qnx-build  qnx800-lean  Up 9 hours",
             "$ qcc -V",
             "\t12.2.0,gcc_ntoaarch64le",
             "$ ./fleet/fleet.sh status",
             "car 1 running, reachable",
             "…",
             "car 8 running, reachable",
             '$ ./fleet/fleet.sh ssh 1 "uname -a"',
             "QNX qnxtarget 8.0.0 2026/10/30-09:09:47EDT QEMU_virt aarch64le",
             "$ ./fleet/run.sh sim/scenarios/fog_breakdown.json video-capture-bd2 human+relay",
             "[sim] cars crashed: 0 of 8 []",
             "  [car 2] driver (human + chainbreak): 1501 decisions,",
             "          update-to-decision mean 52.8 us, worst 2271.2 us, no crash"],
      hl: ["qnx800-lean", "gcc_ntoaarch64le", "QNX qnxtarget 8.0.0", "QEMU_virt aarch64le", "0 of 8", "mean 52.8 us"],
      notes: [{ at: 0.08, t: "<b>Built</b> with the QNX SDP 8.0 compiler, qcc, for 64-bit ARM." },
              { at: 0.34, t: "<b>One QNX 8.0 computer per car</b>: QEMU virtual machines, up to 12 on one laptop." },
              { at: 0.62, t: "<b>A real run</b>: the cars' software on QNX, the road simulated on the host computer." }],
      say: "All of it runs on QNX 8, one virtual machine per car. Only the road and the radio are simulated." },

    /* the payoff: the end of the drive side by side (without Relay the convoy runs into the stopping truck at 23.7-27.5 s) */
    { kind: "replay", chip: "the result", runs: [{ run: "journey-without", label: "Without Relay" }, { run: "journey-with", label: "With Relay" }], car: 3, cam: "drone",
      t0: 20.0, t1: 31.0, pad: 1.4, flat: true, whyAt: 0.35, whyHead: "Three runs, same drive",
      why: "Without Relay: <b>10 of 12 cars crash</b>, every time. With Relay: <b>none</b>, and only the first car hits the pothole hard. Bench-tested: real QNX software, simulated road. Open source.",
      say: "Three runs each. Without Relay, ten of twelve cars crash, every time. With Relay, none. Relay is open source, for any car maker. Drive safe, and keep talking." },
  ],
};
