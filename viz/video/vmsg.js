/* Test film for the message-flow animation: one safety message, followed from car 1 to car 12.
 * Replay: the platform measurement (fleet/bench.sh, bench_line.json), viz/sample/bench-safety.jsonl. */
window.FILM = {
  title: "Relay: one message, twelve QNX cars",
  short: "Relay",
  clean: true,
  scenes: [
    { kind: "replay", chip: "one message", runs: [{ run: "bench-safety", label: "12 QNX 8.0 cars" }], car: 1, fog: false,
      t0: 7.85, t1: 10.9, pad: 1.0, focus: { car: 1, t: 8, kind: "safety" }, scale: 1.4,
      cine: true,
      shots: [
        // 1. low on the verge beside car 2, looking up the queue at car 1 as it sends: the message comes at the camera
        { to: 0.3, car: 1, a: { eye: [-46, 1.4, 5.5], at: [-8, 2.6, 0], fov: 36 }, b: { eye: [-43, 1.6, 5.0], at: [-8, 2.4, 0], fov: 33 } },
        // 2. from the side, travelling with the message down the queue
        { to: 0.5, from: "wave", a: { eye: [14, 6, 34], at: [-6, 1.4, 0], fov: 40 }, b: { eye: [6, 4.5, 30], at: [-10, 1.6, 0], fov: 36 } },
        // 3. rising high and wide over the back of the queue (anchored on car 8) as the last cars get it
        { to: 1, car: 8, scale: 2.6, a: { eye: [20, 16, 44], at: [-30, -6, 0], fov: 44 }, b: { eye: [34, 30, 70], at: [-28, -10, 0], fov: 44 } },
      ],
      tag: "One safety message · each hop slowed down to be seen", tagAt: 0.02,
      say: "This is one safety message on Relay. Car one sends it. Every car that hears it passes it on, until all twelve QNX cars have it." },
  ],
};
