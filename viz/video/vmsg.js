/* Test film for the message-flow animation: one safety message, followed from car 1 to car 12.
 * Replay: the platform measurement (fleet/bench.sh, bench_line.json), viz/sample/bench-safety.jsonl. */
window.FILM = {
  title: "Relay: one message, twelve QNX cars",
  short: "Relay",
  clean: true,
  scenes: [
    { kind: "replay", chip: "one message", runs: [{ run: "bench-safety", label: "12 QNX 8.0 cars" }], car: 1, fog: false,
      t0: 7.85, t1: 11.2, pad: 1.0, focus: { car: 1, t: 8, kind: "safety" }, scale: 1.4,
      shotA: { eye: [30, 20, 62], at: [-2, 0, 0], fov: 38 }, shotB: { eye: [12, 12, 48], at: [-10, 0.5, 0], fov: 34 },
      tag: "One safety message · each hop slowed down to be seen", tagAt: 0.02,
      say: "This is one safety message on Relay. Car one sends it. Every car that hears it passes it on, until all twelve QNX cars have it." },
  ],
};
