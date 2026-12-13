/* Video 1: Relay, the car-to-car messaging platform for QNX. About three minutes.
 * Every sentence has its proof on screen. Numbers: docs/platform-bench.md (fleet/bench.sh, 12 QNX 8.0
 * virtual machines, 13 Dec 2026) and docs/results.md. Replays: viz/sample/bench-safety.jsonl, the
 * recording of the SAFETY bench run. Older cuts: v1-short.js (6 scenes), v1-long.js (13 scenes). */
const big = (rows, foot) => `<div style="display:flex;gap:44px;margin-top:40px">${rows.map(r =>
  `<div data-at="${r.at}" style="flex:1;padding:32px 38px;border-radius:20px;background:rgba(24,33,45,.72);border-top:6px solid ${r.c}">
     <div style="font:700 23px var(--font);letter-spacing:.12em;text-transform:uppercase;color:var(--muted)">${r.k}</div>
     <div style="font:800 112px/1.1 var(--font);color:${r.c};margin:16px 0 8px">${r.v}</div>
     <div style="font:400 29px/1.35 var(--font);color:var(--soft)">${r.d}</div></div>`).join("")}</div>
  <p data-at="0.05" style="font:500 21px var(--mono);color:var(--muted);margin-top:34px">${foot}</p>`;
/* a results table; rows appear one by one */
const table = (head, rows, foot) => `<table style="width:100%;margin-top:34px;border-collapse:collapse;font:500 30px var(--font)">
  <tr>${head.map(h => `<th style="text-align:left;padding:14px 18px;font:700 21px var(--font);letter-spacing:.1em;text-transform:uppercase;color:var(--muted);border-bottom:2px solid rgba(255,255,255,.15)">${h}</th>`).join("")}</tr>
  ${rows.map(r => `<tr data-at="${r.at}">${r.c.map((c, i) => `<td style="padding:16px 18px;border-bottom:1px solid rgba(255,255,255,.08);color:${i ? "var(--soft)" : "#fff"}">${c}</td>`).join("")}</tr>`).join("")}
  </table><p data-at="0.05" style="font:500 21px var(--mono);color:var(--muted);margin-top:28px">${foot}</p>`;
const WAVE = { car: 1, t: 8, kind: "safety" };
const ONE = { run: "bench-safety", label: "12 QNX-enabled cars (QNX 8.0 virtual machines)" };

window.FILM = {
  title: "Relay: car-to-car messaging for QNX",
  short: "Relay",
  clean: true,
  scenes: [
    /* 1. one safety message, followed from car 1 to car 12 (the recorded bench run) */
    { kind: "replay", chip: "one message", runs: [ONE], car: 1, fog: false, cine: true,
      t0: 7.85, t1: 10.9, pad: 0.6, focus: WAVE, scale: 1.4,
      shots: [
        { to: 0.3, car: 1, a: { eye: [-46, 1.4, 5.5], at: [-8, 2.6, 0], fov: 36 }, b: { eye: [-43, 1.6, 5.0], at: [-8, 2.4, 0], fov: 33 } },
        { to: 0.5, from: "wave", a: { eye: [14, 6, 34], at: [-6, 1.4, 0], fov: 40 }, b: { eye: [6, 4.5, 30], at: [-10, 1.6, 0], fov: 36 } },
        { to: 1, car: 8, scale: 2.6, a: { eye: [20, 16, 44], at: [-30, -6, 0], fov: 44 }, b: { eye: [34, 30, 70], at: [-28, -10, 0], fov: 44 } },
      ],
      tag: "Recorded run on 12 QNX 8.0 virtual machines · each hop slowed down to be seen", tagAt: 0.02,
      say: "Twelve QNX-enabled cars in a line. Car one sends a safety message, every car passes it on, and the answer from the twelfth car is back in about sixty milliseconds." },

    /* 2. what it is */
    { kind: "card", chip: "what it is", kicker: "QNX Global Hackathon · Automotive and Mobility", title: "Relay",
      lead: "A car-to-car messaging platform for QNX-enabled cars.",
      points: [{ t: "<b>relayd</b>, a service on every car, and <b>librelay</b>, a small library for apps.", at: 0.2 },
               { t: "Any car maker's app can send and receive: <b>Relay carries the message</b>, the app decides what it means.", at: 0.45 },
               { t: "Messages can be <b>signed</b>, are passed on car to car, and tell the receiver <b>where the sender is</b>: ahead or behind, how far, without GPS.", at: 0.7 }],
      say: "This is Relay, a messaging platform for QNX-enabled cars: a service on every car, and a library for apps. Relay carries the message; the app decides what it means. Messages can be signed, are passed on from car to car, and tell the receiver where the sender is, without GPS." },

    /* 3. inside one car */
    { kind: "diagram", name: "arch", chip: "inside one car",
      say: "Inside one car, relayd is a QNX resource manager. Apps open slash dev slash relay like a file, and every write becomes a QNX message, served at the sender's priority." },

    /* 4. the maker's side: four calls */
    { kind: "code", chip: "an app", file: "car/src/maker_a.c", find: "relay_t *r = relay_open();", lines: 20, wrap: 84,
      skip: [1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 39, 40, 41, 42, 43, 44, 45, 46],
      title: "A car maker's app, in four calls",
      hl: [{ at: 0.04, match: ["relay_open()", "relay_subscribe("], note: "<b>relay_open</b>, <b>relay_subscribe</b>: connect, and choose the message types to hear. Each maker owns a range of types." },
           { at: 0.45, match: ["relay_send("], note: "<b>relay_send</b>: type, maker, urgency, how many times it may be passed on, and the bytes." },
           { at: 0.75, match: ["relay_recv("], note: "<b>relay_recv</b>: the message, with where the sender is." }],
      say: "For a car maker, it is four calls: open, subscribe to your message types, send, and receive. A send says how urgent it is, and how many times it may be passed on." },

    /* 5. three urgencies */
    { kind: "diagram", name: "queues", chip: "three urgencies",
      say: "Three urgencies share one radio. A safety message goes out at once, inside the app's own call. Normal and bulk messages wait in paced queues." },

    /* 6. hops and signatures */
    { kind: "diagram", name: "hops", chip: "passed on",
      say: "In this test the radio reaches seventy metres, so every car passes a message on. Each car drops copies it has already seen, checks the signature, and stops at the hop limit." },

    /* 7. where is the sender */
    { kind: "diagram", name: "gaps", chip: "no GPS",
      say: "Where is the sender? A car's front lidar and the rear lidar of the car ahead measure the same gap. When they match, the cars know their order." },

    /* 8. why QNX */
    { kind: "card", chip: "why QNX", title: "A busy app takes 79% of the processor", small: true, top: 120,
      html: big([{ k: "QNX as designed", v: "0.066 ms", d: "longest wait for Relay's request thread, in one 8-second kernel trace", c: "var(--blue)", at: 0.35 },
                 { k: "Priority inheritance off", v: "400 ms", d: "the same wait, one QNX setting changed", c: "#ff5d5d", at: 0.65 }],
                "measured in a QNX kernel trace · tools/trace_report.py · docs/results.md"),
      say: "Why QNX? A busy app takes almost eighty percent of one car's processor. Relay's request thread waited at most sixty-six microseconds. Switch off one QNX setting, priority inheritance, and it waited four hundred milliseconds." },

    /* 9. the platform, measured: delivery and time */
    { kind: "card", chip: "measured", title: "12 QNX-enabled cars, 120 pings each run, 11 cars answer", small: true, top: 100,
      html: table(["Test", "Delivered", "Round trip, 1 hop / 6 hops", "Time inside Relay"], [
        { at: 0.12, c: ["Safety, clear radio", "100%", "7.6 / 58.7 ms", "0.14 ms"] },
        { at: 0.28, c: ["Normal, clear radio", "100%", "20.3 / 152.6 ms", "0.09 ms"] },
        { at: 0.44, c: ["10% / 30% / 50% of frames lost", "94% / 62% / 20%", "about the same", "about 0.1 ms"] },
        { at: 0.62, c: ["Every car 80% busy, app above the load", "100%", "8.2 / 66.1 ms", "0.16 ms"] },
        { at: 0.78, c: ["Same, app below the load", "100%", "up to 500 ms", "up to 397 ms"] }],
        "medians · round trip includes the simulated radio and the laptop's virtual network · fleet/bench.sh · docs/platform-bench.md"),
      say: "Measured on twelve QNX-enabled cars: on a clear radio every message arrives, and Relay's own work is a tenth of a millisecond. Lose frames and delivery drops; Relay does not resend. Make every car eighty percent busy, and an app above the load gets safety messages over six hops in sixty-six milliseconds, not fifty-nine." },

    /* 10. the position, measured */
    { kind: "card", chip: "measured", title: "Where is the sender? Against the simulator's truth", small: true, top: 120,
      html: big([{ k: "Once placed", v: "0.3 m", d: "median error; with frames lost, a few are off by one car (30 m)", c: "var(--blue)", at: 0.3 },
                 { k: "50% of frames lost", v: "6 of 11", d: "cars never placed the sender: the weak spot", c: "#ff5d5d", at: 0.62 }],
                "fleet/bench.sh · tools/bench_report.py · docs/platform-bench.md"),
      say: "Once placed, half the answers are within thirty centimetres; with frames lost, a few are off by one car. At half the frames lost, six of eleven cars never place the sender: the weak spot." },

    /* 11. break it */
    { kind: "card", chip: "break it", title: "We kill Relay in the middle of a drive", small: true, top: 120,
      html: big([{ k: "Killed", v: "4.8 ms", d: "until QNX has it running again (worst of 3 runs)", c: "var(--blue)", at: 0.3 },
                 { k: "Crashed", v: "14.4 ms", d: "after a deliberate crash (worst of 3 runs)", c: "var(--blue)", at: 0.6 }],
                "car 6 · runs clear1-3-journey-with · docs/results.md"),
      say: "Then we break it. Kill Relay in the middle of a drive, and it is back within five milliseconds. Crash it, and it is back in fourteen." },

    /* 12. the real thing: screen recording, 12 Dec 2026 */
    { kind: "footage", chip: "running on QNX 8.0", src: "captures/fleet-run-2026-12-12.mp4",
      title: "screen recording · the real fleet on this laptop, 12 Dec 2026 · sped up",
      say: "Real footage: eight QNX 8 virtual machines on one laptop. They boot, get the software, and drive a fog test with an example driving app. Zero of eight crash." },

    /* 13. for makers, and the limits */
    { kind: "card", chip: "for car makers", title: "What a car maker would swap in", small: true, top: 110,
      points: [{ t: "Relay talks to <b>/dev/radio</b> and <b>/dev/vehicle</b>. Drivers that offer the same devices can replace carlink. Tested in simulation only.", at: 0.12 },
               { t: "<b>radio_net</b> already sends the frames through QNX's own network stack, on a network card.", at: 0.38 },
               { t: "Simulated here: the road, the sensors and the radio. Messages use Relay's own format, not yet the ETSI or SAE standards.", at: 0.62 }],
      say: "Relay reads the radio and sensors as QNX devices. Drivers that offer the same devices can replace our simulator link; we tested only in simulation. And the messages use Relay's own format, not yet a standard one." },

    /* 14. end */
    { kind: "card", chip: "open source", title: "Relay", lead: "Car-to-car messaging for QNX-enabled cars.",
      html: `<p data-at="0.3" style="font:600 40px var(--mono);color:var(--blue);margin-top:50px">github.com/GelidGeorge/qnx-relay</p>`,
      say: "Relay is open source. Cars that talk, on QNX." },
  ],
};
