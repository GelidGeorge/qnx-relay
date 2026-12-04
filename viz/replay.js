/* Relay replay: shared loading code for the 2D (index.html) and 3D (3d.html) pages.
 * A run is a world.jsonl file: one header line, then one frame per line (20 a second). */
"use strict";
/* ---------- loading ---------- */
function parseRun(text, name) {
  const lines = text.split("\n").filter(Boolean).map(l => JSON.parse(l));
  const head = lines[0], frames = lines.slice(1);
  const run = { name, head, frames, events: [], idToCar: {}, crashedFinal: 0, cars: 0 };
  run.cars = frames[0].cars.length;
  const last = frames[frames.length - 1];
  // cars already wrecked when the run starts are part of the scene, not counted
  run.wrecked = new Set(frames[0].cars.filter(c => c.crashed).map(c => c.id));
  run.cars -= run.wrecked.size;
  run.crashedFinal = last.cars.filter(c => c.crashed && !run.wrecked.has(c.id)).length;
  run.duration = last.t;
  // radio: decode the Relay envelope header (sniffer view) and build an event log
  const firstSeen = new Set();
  for (const f of frames) {
    for (const r of f.radio || []) {
      const e = decodeEnv(r.hdr);
      r.env = e;
      if (e && e.hops === 0) run.idToCar[e.origin] = r.from;
    }
    for (const c of f.collisions || []) {
      run.events.push({ t: c.t, cls: "crash",
        text: `car ${c.a} hit ${c.b === "stalled_truck" ? "the stalled truck" : "car " + c.b} at ${c.impact_speed_kmh} km/h` });
    }
  }
  const originStart = {};
  for (const f of frames) for (const r of f.radio || []) {
    const e = r.env;
    if (!e || e.type !== 1) continue;
    if (!(e.origin in originStart)) originStart[e.origin] = r.t;
    // the first wave of the first warning is the story: bold; later cars' first waves: medium
    r.fresh = r.t - originStart[e.origin] < 0.6 ? (Object.keys(originStart)[0] == e.origin ? 2 : 1) : 0;
  }
  for (const f of frames) for (const r of f.radio || []) {
    const e = r.env;
    if (!e || e.type !== 1) continue;                // HAZARD only
    const key = e.origin + ":" + e.hops;
    const oc = run.idToCar[e.origin];
    if (e.hops === 0 && !firstSeen.has("o" + e.origin)) {
      firstSeen.add("o" + e.origin);
      run.events.push({ t: r.t, cls: "warn", kind: r.from === firstHazardOrigin(run) ? "origin" : "",
                        text: `car ${r.from}: lidar sees danger → Relay safety warning` });
    } else if (e.hops > 0 && !firstSeen.has(key) && oc === firstHazardOrigin(run)) {
      firstSeen.add(key);
      run.events.push({ t: r.t, cls: "warn", kind: "hop",
                        text: `car ${r.from} passes car ${oc}'s warning on (hop ${e.hops})` });
    }
  }
  // when each car started braking hard, swerved or slowed, from the frames
  const braking = new Set(), swerved = new Set(), slowed = new Set();
  for (const f of frames) for (const c of f.cars) {
    if (!braking.has(c.id) && c.cmd < -1.5 && !c.crashed) {
      braking.add(c.id);
      run.events.push({ t: f.t, cls: "", text: `car ${c.id} brakes` });
    }
    if (c.swerve && !swerved.has(c.id)) {
      swerved.add(c.id);
      run.events.push({ t: f.t, cls: "warn", text: `car ${c.id} can't stop in time: steers onto the hard shoulder` });
    }
    if (c.caution && !slowed.has(c.id)) {
      slowed.add(c.id);
      run.events.push({ t: f.t, cls: "warn", text: `car ${c.id}${c.dir < 0 ? " (oncoming)" : ""}: its lane is blocked ahead → slows down` });
    }
  }
  const o = run.events.find(e => e.kind === "origin"), hops = run.events.filter(e => e.kind === "hop");
  if (o && hops.length) {
    const ms = Math.round((hops[hops.length - 1].t - o.t) * 1000);
    // the last car's own retransmission is counted as a hop, so it received after one fewer
    const n = Math.max(...hops.map(h => +h.text.match(/hop (\d+)/)[1])) - 1;
    run.reach = `first warning reached the back of the line after ${n} relay${n === 1 ? "" : "s"}, ` +
                (ms <= 10 ? "within one 10 ms simulator step" : `within ${ms} ms`);
  }
  const stopped = last.cars.filter(c => !c.crashed && c.v < 0.1).map(c => c.id);
  if (stopped.length) run.events.push({ t: last.t, cls: "ok", text: `stopped safely: car ${stopped.join(", ")}` });
  run.events.sort((a, b) => a.t - b.t);
  return run;
}
function firstHazardOrigin(run) {
  if (run._fho !== undefined) return run._fho;
  for (const f of run.frames) for (const r of f.radio || [])
    if (r.env && r.env.type === 1 && r.env.hops === 0) return (run._fho = r.from);
  return (run._fho = null);
}
function decodeEnv(hex) {
  if (!hex || hex.length < 76) return null;
  const b = new Uint8Array(hex.match(/../g).map(h => parseInt(h, 16)));
  const v = new DataView(b.buffer);
  if (v.getUint16(0, true) !== 0x5952) return null;
  return { urgency: b[3], type: v.getUint16(4, true), origin: v.getUint32(8, true),
           msg: v.getUint32(12, true), sender: v.getUint32(16, true), hops: b[20], hopLimit: b[21] };
}

function frameAt(run, tt) {
  const fr = run.frames, hz = run.head.frame_hz || 20;
  let i = Math.min(fr.length - 2, Math.max(0, Math.floor((tt - fr[0].t) * hz)));
  while (i < fr.length - 2 && fr[i + 1].t <= tt) i++;
  while (i > 0 && fr[i].t > tt) i--;
  const a = fr[i], b = fr[i + 1], k = Math.max(0, Math.min(1, (tt - a.t) / ((b.t - a.t) || 1)));
  const cars = a.cars.map((c, j) => {
    const d = b.cars[j];
    return { ...c, x: c.x + (d.x - c.x) * k, y: c.y + (d.y - c.y) * k, v: c.v + (d.v - c.v) * k,
             crashed: k < 0.5 ? c.crashed : d.crashed, cmd: k < 0.5 ? c.cmd : d.cmd, hazard: k < 0.5 ? c.hazard : d.hazard };
  });
  return { t: tt, cars, obstacles: a.obstacles, idx: i };
}
