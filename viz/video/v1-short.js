/* Video 1, short: only what the screen can show. Each sentence has its proof in the picture.
 * Replays are the bundled recordings of sim/scenarios/journey.json (viz/sample/journey-*);
 * every number is from docs/results.md. The longer 13-scene version is v1-long.js. */
const big = (rows, foot) => `<div style="display:flex;gap:48px;margin-top:40px">${rows.map((r, i) =>
  `<div data-at="${r.at}" style="flex:1;padding:34px 40px;border-radius:20px;background:rgba(24,33,45,.72);border-top:6px solid ${r.c}">
     <div style="font:700 24px var(--font);letter-spacing:.12em;text-transform:uppercase;color:var(--muted)">${r.k}</div>
     <div style="font:800 128px/1.1 var(--font);color:${r.c};margin:18px 0 8px">${r.v}</div>
     <div style="font:400 30px/1.35 var(--font);color:var(--soft)">${r.d}</div></div>`).join("")}</div>
  <p data-at="0.05" style="font:500 21px var(--mono);color:var(--muted);margin-top:34px">${foot}</p>`;

window.FILM = {
  title: "Relay: cars that talk through fog, on QNX",
  short: "Relay",
  clean: true,
  scenes: [
    /* 1. the result first: the end of the same drive, side by side; both counters already final */
    { kind: "replay", chip: "the result", runs: [{ run: "journey-without", label: "Without Relay" }, { run: "journey-with", label: "With Relay" }], car: 3, cam: "drone",
      t0: 27.7, t1: 32.0, pad: 1.0, tag: "Simulated road and fog · each driver sees 35 m", tagAt: 0.02,
      say: "Twelve cars on a foggy road. Each driver can see thirty-five metres. On the left, every car is on its own: ten of twelve crash. On the right, the same drive with Relay: none do." },

    /* 2. what it is */
    { kind: "card", chip: "the idea", kicker: "QNX Global Hackathon · Automotive and Mobility", title: "Relay",
      lead: "Cars can't see through fog. They can talk through it.",
      points: [{ t: "The first car that finds danger <b>warns the cars behind it</b>.", at: 0.3 },
               { t: "A <b>service and a library</b> for QNX-enabled cars.", at: 0.55 },
               { t: "<b>A late warning saves nobody.</b>", at: 0.78 }],
      say: "This is Relay. The first car that finds danger warns the cars behind it. It is a service and a library for QNX-enabled cars. And a late warning saves nobody." },

    /* 3. why QNX: docs/results.md, QNX kernel trace of car 1 */
    { kind: "card", chip: "why QNX", title: "A busy app takes 79% of the processor", small: true, top: 120,
      html: big([{ k: "QNX as designed", v: "0.066 ms", d: "longest wait for Relay's safety thread", c: "var(--blue)", at: 0.35 },
                 { k: "Priority inheritance off", v: "400 ms", d: "the same wait, one QNX setting changed", c: "#ff5d5d", at: 0.65 }],
                "measured in a QNX kernel trace · tools/trace_report.py · docs/results.md"),
      say: "Why QNX? A busy app takes almost eighty percent of one car's processor. Relay's safety thread waits at most sixty-six microseconds. Switch off one QNX setting, priority inheritance, and it waits four hundred milliseconds." },

    /* 4. restart: car 6, three runs, docs/results.md */
    { kind: "card", chip: "break it", title: "We kill Relay in the middle of the drive", small: true, top: 120,
      html: big([{ k: "Killed", v: "4.8 ms", d: "until QNX has it running again (worst of 3 runs)", c: "var(--blue)", at: 0.3 },
                 { k: "Crashed", v: "14.4 ms", d: "after a deliberate crash (worst of 3 runs)", c: "var(--blue)", at: 0.6 }],
                "car 6 · runs clear1-3-journey-with · docs/results.md"),
      say: "Now we break it. Kill Relay in the middle of the drive, and it is back within five milliseconds. Crash it, and it is back in fourteen." },

    /* 5. the real thing: screen recording, 12 Dec 2026 */
    { kind: "footage", chip: "running on QNX 8.0", src: "captures/fleet-run-2026-12-12.mp4",
      title: "screen recording · the real fleet on this laptop, 12 Dec 2026 · sped up",
      say: "This is the real thing: eight QNX 8 virtual machines on one laptop. They boot, get the software, and drive a fog test. Zero of eight crash." },

    /* 6. end */
    { kind: "card", chip: "open source", title: "Relay", lead: "Cars can't see through fog. They can talk through it.",
      html: `<p data-at="0.3" style="font:600 40px var(--mono);color:var(--blue);margin-top:50px">github.com/GelidGeorge/qnx-relay</p>`,
      say: "Relay is open source. Drive safe, and keep talking." },
  ],
};
