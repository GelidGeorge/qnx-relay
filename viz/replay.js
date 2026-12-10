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
  const lanesY = head.lanes || [0, 3.5];
  run.potholes = ((head.scenario || {}).potholes || []).map(p => ({ ...p, y: lanesY[p.lane || 0] }));
  // radio: decode the Relay envelope header (sniffer view) and build an event log
  const firstSeen = new Set();
  for (const f of frames) {
    for (const r of f.radio || []) {
      const e = decodeEnv(r.hdr);
      r.env = e;
      if (e && e.hops === 0) run.idToCar[e.origin] = r.from;
    }
    for (const h of f.pothole_hits || [])
      run.events.push({ t: h.t, cls: h.kmh > 40 ? "crash" : "ok", text: `car ${h.car} hits the pothole at ${Math.round(h.kmh)} km/h` +
        (h.kmh > 40 ? ": hard, likely damage" : ": slowly, no damage") });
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
    if (e.hz && e.hz.kind === 6) {                   // HAZARD_OVER: the all clear
      if (e.hops === 0 && !firstSeen.has("x" + e.origin)) {
        firstSeen.add("x" + e.origin);
        run.events.push({ t: r.t, cls: "mnv", text: `car ${r.from}: danger over → Relay all clear` });
      }
      continue;
    }
    if (e.hops === 0 && !firstSeen.has("o" + e.origin)) {
      firstSeen.add("o" + e.origin);
      run.events.push({ t: r.t, cls: "warn", kind: r.from === firstHazardOrigin(run) ? "origin" : "",
                        text: e.hz && e.hz.kind === 4 ? (r.from === firstHazardOrigin(run) ? `car ${r.from}'s wheel feels the pothole (no sensor saw it) → Relay warning`
                                                                                         : `car ${r.from} felt it too → repeats the warning`)
                                                     : `car ${r.from}: lidar sees danger → Relay safety warning` });
    } else if (e.hops > 0 && !firstSeen.has(key) && oc === firstHazardOrigin(run)) {
      firstSeen.add(key);
      run.events.push({ t: r.t, cls: "warn", kind: "hop",
                        text: `car ${r.from} passes car ${oc}'s warning on (hop ${e.hops})` });
    }
  }
  // when each car started braking hard, swerved or slowed, from the frames
  const braking = new Set(), swerved = new Set(), slowed = new Set(), holed = new Set(), advised = new Set();
  for (const f of frames) {                    // one line per moment, however many cars slow
    const now = f.cars.filter(c => c.pothole && !holed.has(c.id)).map(c => c.id);
    now.forEach(id => holed.add(id));
    if (now.length) run.events.push({ t: f.t, cls: "mnv", text: now.length > 1
      ? `cars ${now.slice(0, -1).join(", ")} and ${now[now.length - 1]}: pothole ahead (Relay) → slow to 30 km/h`
      : `car ${now[0]}: pothole ahead (Relay) → slows to 30 km/h` });
  }
  for (const f of frames) for (const c of f.cars) {
    if (!braking.has(c.id) && c.cmd < -1.5 && !c.crashed && !c.pothole) {
      braking.add(c.id);
      run.events.push({ t: f.t, cls: "", text: `car ${c.id} brakes` });
    }
    if (c.swerve && !swerved.has(c.id)) {
      swerved.add(c.id);
      run.events.push({ t: f.t, cls: "warn", text: `car ${c.id} can't stop in time: steers onto the hard shoulder` });
    }
    if (c.advisor && !advised.has(c.id)) {
      advised.add(c.id);
      run.events.push({ t: f.t, cls: "warn", text: `car ${c.id}: risk advisor (neural network on the car) rates this too risky → holds a slower speed` });
    }
    if (c.caution && !slowed.has(c.id)) {
      slowed.add(c.id);
      run.events.push({ t: f.t, cls: "warn", text: `car ${c.id}${c.dir < 0 ? " (oncoming)" : ""}: its lane is blocked ahead → slows down` });
    }
  }
  analyseMoves(run);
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
/* Lane changes, Relay manoeuvre messages (type 3: "please make me a gap") and "don't
 * overtake", worked out from the frames. The log keeps only each message's envelope, so
 * who asked and who answered is inferred: a car that sends manoeuvre messages while its own
 * lane is reported blocked (or that then changes lane) is asking; the others are answering.
 *   run.moves[id]  = [{t0, t1, from, to, swerve}]   lateral moves between lanes
 *   run.signals[id] = [{t0, t1, side}]               turn signal on (side: +1 towards +y)
 *   run.mnv = { asker: Set, firstAsk: {id: t}, sends: {id: [t]}, askedFor: {id: lane} }
 * Overtaking (newer logs decode the manoeuvre bytes): a car that sends REQUEST PASS or
 * PASSING asks the oncoming lane; cars that send REJECT ONCOMING answer "I'm in that lane".
 *   run.pass = { asks: {id: [t]}, answers: {id: [t]}, target: {id: car id being passed} } */
const T_MANOEUVRE = 3, T_BEACON = 0x100;
const MNV_REQUEST = 1, MNV_ACCEPT = 2, MNV_REJECT = 3, MNV_PASS = 2, MNV_PASSING = 3, MNV_R_ONCOMING = 5;
const MNV_KEEP_GAP = 4, MNV_STOP = 5, MNV_FOLLOW = 6, MNV_ACT_KEEP_ROOM = 3, MNV_ACT_STOPPING = 5;
const REQ_NAME = { 4: "KEEP DISTANCE", 5: "STOP", 6: "FOLLOW ME" };
const REJ_NAME = { 3: "braking", 4: "not safe now", 6: "too fast for what its lidar sees", 7: "its risk advisor says too risky now" };
const isReqKind = w => w === MNV_KEEP_GAP || w === MNV_STOP || w === MNV_FOLLOW;
const isPassMsg = e => e && e.mnv && ((e.mnv.op === MNV_REQUEST && (e.mnv.what === MNV_PASS || e.mnv.what === MNV_PASSING)) ||
                                      (e.mnv.op === MNV_REJECT && e.mnv.what === MNV_R_ONCOMING));
const ids = l => l.length > 1 ? `cars ${l.slice(0, -1).join(", ")} and ${l[l.length - 1]}` : `car ${l[0]}`;
// the car directly ahead of car c in its lane, going its way
function carAhead(run, f, c) {
  let best = null;
  for (const o of f.cars) if (o.id !== c.id && o.dir === c.dir && laneOf(run, o.y) === laneOf(run, c.y) &&
                             (o.x - c.x) * c.dir > 0 && (!best || Math.abs(o.x - c.x) < Math.abs(best.x - c.x))) best = o;
  return best;
}
function laneOf(run, y) {
  const lanes = run.head.lanes || [0, 3.5];
  return lanes.reduce((b, ly, i) => Math.abs(ly - y) < Math.abs(lanes[b] - y) ? i : b, 0);
}
function laneName(run, i) {
  if (i === run.head.shoulder_lane) return "the hard shoulder";
  const two = run.laneDir && run.laneDir.some(d => d < 0);           // two-way road: say which way
  return `lane ${i}` + (two ? (run.laneDir[i] < 0 ? " (westbound)" : " (eastbound)") : "");
}
function analyseMoves(run) {
  const lanes = run.head.lanes || [0, 3.5], sc = run.head.scenario || {};
  // which way each lane runs: from the scenario, else from the cars in it at the start
  run.laneDir = sc.lane_dirs ? sc.lane_dirs.slice() : lanes.map((_, i) => {
    const c = run.frames[0].cars.find(c => laneOf(run, c.y) === i);
    return c ? (c.dir < 0 ? -1 : 1) : (i === run.head.shoulder_lane ? 0 : 1);
  });
  run.moves = {}; run.signals = {};
  const open = {}, lastY = {};
  for (const f of run.frames) for (const c of f.cars) {
    const py = lastY[c.id]; lastY[c.id] = c.y;
    if (py === undefined || c.crashed) continue;
    const moving = Math.abs(c.y - py) > 0.01;
    let m = open[c.id];
    if (moving && !m) m = open[c.id] = { t0: f.t, t1: f.t, y0: py, y1: c.y, swerve: false, still: 0 };
    if (!m) continue;
    if (moving) { m.t1 = f.t; m.y1 = c.y; m.still = 0; m.swerve = m.swerve || !!c.swerve; }
    else if (++m.still >= 3) {
      const from = laneOf(run, m.y0), to = laneOf(run, m.y1);
      if (from !== to) (run.moves[c.id] = run.moves[c.id] || []).push({ t0: m.t0, t1: m.t1, from, to, swerve: m.swerve });
      delete open[c.id];
    }
  }
  // manoeuvre messages
  const mnv = run.mnv = { asker: new Set(), firstAsk: {}, sends: {}, askedFor: {} };
  const pass = run.pass = { asks: {}, answers: {}, target: {}, room: {} }, passNonces = new Set();
  // requests to the cars behind (KEEP DISTANCE / STOP / FOLLOW ME) and their answers, by nonce
  const reqs = run.reqs = {};
  for (const f of run.frames) for (const r of f.radio || []) {
    const m = r.env && r.env.type === T_MANOEUVRE && r.env.mnv;
    if (!m) continue;
    if (isPassMsg(r.env)) passNonces.add(m.nonce);
    if (m.op === MNV_REQUEST && isReqKind(m.what) && r.env.hops === 0 && !reqs[m.nonce])
      reqs[m.nonce] = { from: r.from, what: m.what, arg: m.arg, t0: r.t, sends: [], replies: {} };
  }
  for (const f of run.frames) for (const r of f.radio || []) {
    const m = r.env && r.env.type === T_MANOEUVRE && r.env.mnv, q = m && reqs[m.nonce];
    if (!q || r.env.hops !== 0) continue;
    if (m.op === MNV_REQUEST) q.sends.push(r.t);
    else if (m.op === MNV_ACCEPT || m.op === MNV_REJECT)
      (q.replies[r.from] = q.replies[r.from] || []).push({ t: r.t, op: m.op, what: m.what, arg: m.arg });
    else if (m.op === 4 || m.op === 5) q.end = r.t;
  }
  for (const f of run.frames) for (const r of f.radio || []) {
    if (!r.env || r.env.type !== T_MANOEUVRE) continue;
    if (r.env.mnv && reqs[r.env.mnv.nonce]) continue;                                    // a request's own traffic
    if (r.env.mnv && r.env.mnv.op === MNV_ACCEPT && r.env.mnv.what === MNV_ACT_KEEP_ROOM && passNonces.has(r.env.mnv.nonce)) {
      (pass.room[r.from] = pass.room[r.from] || []).push(r.t);                           // the car behind keeps room
      continue;
    }
    if (r.env.mnv && passNonces.has(r.env.mnv.nonce) && !isPassMsg(r.env)) continue;    // a pass's DONE
    if (isPassMsg(r.env)) {
      const k = r.env.mnv.op === MNV_REQUEST ? "asks" : "answers";
      (pass[k][r.from] = pass[k][r.from] || []).push(r.t);
      continue;
    }
    (mnv.sends[r.from] = mnv.sends[r.from] || []).push(r.t);
  }
  const frameT = tt => run.frames.find(f => f.t >= tt) || run.frames[run.frames.length - 1];
  const at = (id, tt) => frameT(tt).cars.find(c => c.id === id) || null;
  analysePass(run, frameT);
  analyseRequests(run);
  for (const id of Object.keys(mnv.sends).map(Number)) {
    const t0 = mnv.sends[id][0], c = at(id, t0), mv = (run.moves[id] || []).find(m => !m.swerve && m.t0 >= t0 - 0.5);
    if ((c && c.caution) || mv) {
      mnv.asker.add(id); mnv.firstAsk[id] = t0;
      const from = c ? laneOf(run, c.y) : 0;
      mnv.askedFor[id] = mv ? mv.to : lanes.findIndex((_, i) => i !== from && i !== run.head.shoulder_lane &&
                                                       run.laneDir[i] === run.laneDir[from]);
      run.events.push({ t: t0, cls: "mnv", text: `car ${id} asks the cars in ${laneName(run, mnv.askedFor[id])} to make a gap (Relay)` });
    }
  }
  for (const id of Object.keys(mnv.sends).map(Number)) if (!mnv.asker.has(id)) {
    const c = at(id, mnv.sends[id][0]);
    const who = [...mnv.asker].filter(a => mnv.firstAsk[a] <= mnv.sends[id][0]).sort((x, y) => x - y);
    const a = c ? c.a : 0;
    run.events.push({ t: mnv.sends[id][0], cls: "mnv", text: `car ${id} answers` +
      (who.length > 1 ? ` cars ${who.slice(0, -1).join(", ")} and ${who[who.length - 1]}` : who.length ? ` car ${who[0]}` : "") +
      (a < -0.3 ? ": slows down to open a gap" : a > 0.3 ? ": speeds up to open a gap" : "") });
  }
  // turn signals and lane-change events
  for (const [id, list] of Object.entries(run.moves)) for (const m of list) {
    const side = Math.sign(lanes[m.to] - lanes[m.from]);
    if (m.pass) { (run.signals[id] = run.signals[id] || []).push({ t0: m.t0 - 1.0, t1: m.t1, side }); continue; }
    const ask = mnv.firstAsk[id];
    const from = m.swerve ? m.t0 - 0.15 : ask !== undefined && ask < m.t0 && m.t0 - ask < 10 ? ask : m.t0 - 1.0;
    (run.signals[id] = run.signals[id] || []).push({ t0: from, t1: m.t1, side });
    if (!m.swerve) run.events.push({ t: m.t0, cls: ask !== undefined ? "mnv" : "",
      text: `car ${id} moves into ${laneName(run, m.to)}` + (ask !== undefined ? ": its own lidar sees the gap" : "") });
  }
  for (const id of mnv.asker) if (!(run.moves[id] || []).some(m => !m.swerve)) {   // asked, never moved
    const side = Math.sign(lanes[mnv.askedFor[id]] - lanes[laneOf(run, at(id, mnv.firstAsk[id]).y)]) || 1;
    const last = mnv.sends[id][mnv.sends[id].length - 1];
    (run.signals[id] = run.signals[id] || []).push({ t0: mnv.firstAsk[id], t1: last + 0.3, side });
  }
  const told = new Set();                     // one line per moment, however many cars are told
  for (const f of run.frames) {
    const now = f.cars.filter(c => c.no_overtake && !c.crashed && !told.has(c.id));
    if (!now.length) continue;
    now.forEach(c => told.add(c.id));
    const name = c => c.id + (c.dir < 0 ? " (oncoming)" : "");
    const ids = now.length > 1 ? `cars ${now.slice(0, -1).map(name).join(", ")} and ${name(now[now.length - 1])}` : `car ${name(now[0])}`;
    run.events.push({ t: f.t, cls: "", text: `${ids}: told not to overtake, the other lane is blocked ahead` });
  }
}
/* Overtaking: moves out into a lane whose traffic comes the other way (and back), the
 * Relay requests before them and the oncoming cars' answers. */
function analysePass(run, frameT) {
  const pass = run.pass, ev = run.events;
  const dirOf = id => (run.frames[0].cars.find(c => c.id === id) || {}).dir || 1;
  for (const [sid, list] of Object.entries(run.moves)) {
    const id = +sid;
    for (const m of list) {
      if (m.swerve) continue;
      const out = run.laneDir[m.to] === -dirOf(id), back = run.laneDir[m.from] === -dirOf(id);
      if (!out && !back) continue;
      m.pass = out ? "out" : "back";
      const f = frameT(m.t0), c = f.cars.find(c => c.id === id);
      if (out) {
        const a = c && carAhead(run, f, c);
        if (a) pass.target[id] = a.id;
        const asked = (pass.asks[id] || []).some(t => t < m.t0);
        ev.push({ t: m.t0, cls: asked ? "mnv" : "warn", text: `car ${id} pulls out to overtake` +
          (a ? ` car ${a.id}` : "") + (asked ? ": its own lidar sees the oncoming lane clear and no oncoming car has answered for 1 s"
                                             : `: its lidar sees the oncoming lane clear, but in fog only ${Math.round(run.head.lidar_range || 35)} m of it`) });
      } else ev.push({ t: m.t0, cls: "ok", text: `car ${id} is past car ${pass.target[id] ?? "?"}: back into ${laneName(run, m.to)}` });
    }
  }
  for (const [sid, ts] of Object.entries(pass.asks))
    ev.push({ t: ts[0], cls: "mnv", text: `car ${sid} is stuck behind slower traffic: asks the oncoming lane through Relay before overtaking` });
  // answers: one line per moment for the first answers, and when each oncoming car goes quiet
  const firsts = Object.entries(pass.answers).map(([id, ts]) => [+id, ts[0], ts[ts.length - 1]]).sort((a, b) => a[1] - b[1]);
  const asker = Object.keys(pass.asks)[0] ?? "?";
  for (let i = 0; i < firsts.length;) {
    let j = i; while (j < firsts.length && firsts[j][1] - firsts[i][1] < 0.5) j++;
    const who = firsts.slice(i, j).map(a => a[0]);
    ev.push({ t: firsts[i][1], cls: "mnv", text: `${ids(who)} (oncoming) answer${who.length > 1 ? "" : "s"} car ${asker}: ` +
              `"I'm in that lane, coming towards you" → car ${asker} waits` });
    i = j;
  }
  for (const [id, , last] of firsts)
    ev.push({ t: last, cls: "", text: `car ${id} (oncoming) has gone past car ${asker}: stops answering` });
  for (const [id, ts] of Object.entries(pass.room))
    ev.push({ t: ts[0], cls: "mnv", text: `car ${id}, behind car ${asker}, answers: "I'll keep room behind the car you're passing and won't overtake"` });
}
/* Requests to the cars behind: one line when each is made, one line grouping the first
 * answers (who accepts, keeping what; who rejects, why), one line for each change of mind. */
function analyseRequests(run) {
  const ev = run.events;
  for (const q of Object.values(run.reqs).sort((a, b) => a.t0 - b.t0)) {
    const what = REQ_NAME[q.what];
    ev.push({ t: q.t0, cls: "mnv", text: `car ${q.from} asks the cars behind it through Relay: ${what}` +
      (q.what === MNV_STOP ? ` (it will stop ${Math.round(q.arg)} m ahead)` : ` at ${Math.round(q.arg)} m`) });
    const firsts = Object.entries(q.replies).map(([id, l]) => [+id, l[0]]).sort((a, b) => a[1].t - b[1].t);
    if (!firsts.length) { ev.push({ t: q.t0 + 0.5, cls: "warn", text: `no car answers car ${q.from}'s ${what}: silence is not a yes` }); continue; }
    const yes = firsts.filter(([, a]) => a.op === MNV_ACCEPT), no = firsts.filter(([, a]) => a.op === MNV_REJECT);
    const range = l => { const v = l.map(([, a]) => Math.round(a.arg)); const lo = Math.min(...v), hi = Math.max(...v); return lo === hi ? `${lo} m` : `${lo}-${hi} m`; };
    const t1 = firsts[firsts.length - 1][1].t;
    if (yes.length) ev.push({ t: t1, cls: "ok", text: `${ids(yes.map(a => a[0]))} accept${yes.length > 1 ? "" : "s"} car ${q.from}'s ${what}: ` +
      (q.what === MNV_STOP ? `each stops in its own slot behind it` : `keeping ${range(yes)} (never less than it can stop from)`) });
    for (const [id, a] of no) ev.push({ t: a.t, cls: "warn", text: `car ${id} rejects car ${q.from}'s ${what}: ${REJ_NAME[a.what] || "not safe"}` });
  }
}
// what a car is doing about lane changes at time tt, or null
function moveStatus(run, c, tt) {
  const lanes = run.head.lanes || [0, 3.5], mnv = run.mnv, pass = run.pass;
  if (c.pothole && !c.crashed) {
    const p = (run.potholes || []).map(p => (p.x - c.x) * (c.dir < 0 ? -1 : 1)).filter(d => d > -5).sort((a, b) => a - b)[0];
    return { cls: "mnv", text: `slowing to 30 km/h for a pothole Relay reported` + (p !== undefined ? ` ${Math.max(0, Math.round(p))} m ahead` : " ahead") +
      " (no lidar or camera can see it)" };
  }
  const recentIn = (l, w) => (l || []).some(s => s <= tt && tt - s < w);
  for (const q of Object.values(run.reqs || {})) {        // requests to the cars behind
    if (tt < q.t0 || (q.end !== undefined && tt > q.end + 0.3)) continue;
    if (q.from === c.id && recentIn(q.sends, q.what === MNV_STOP ? 0.5 : 1.5)) {
      const l = Object.values(q.replies).map(r => r.filter(a => a.t <= tt).pop()).filter(Boolean);
      const y = l.filter(a => a.op === MNV_ACCEPT).length, n = l.length - y;
      return { cls: "mnv", text: `asking the cars behind: ${REQ_NAME[q.what]}` + (q.what === MNV_STOP ? "" : ` at ${Math.round(q.arg)} m`) +
        ` · ${y} accept${n ? `, ${n} reject` : ""}` };
    }
    const mine = (q.replies[c.id] || []).filter(a => a.t <= tt).pop();
    if (mine && c.asked) return { cls: "mnv", text: `car ${q.from} asked ${REQ_NAME[q.what]}: accepted, ` +
      (mine.what === MNV_ACT_STOPPING ? `stopping in its own slot` : `keeping ${Math.round(mine.arg)} m`) };
    if (mine && mine.op === MNV_REJECT && tt - mine.t < 3) return { cls: "warn", text: `car ${q.from} asked ${REQ_NAME[q.what]}: rejected, ${REJ_NAME[mine.what] || "not safe"}` };
  }
  if (c.advisor && !c.crashed) return { cls: "warn", text: "risk advisor (on-board neural network): too fast for what the lidar sees here → slowing" };
  if (recentIn(pass.room[c.id], 1.2)) return { cls: "mnv", text: `the car ahead is overtaking: keeping room behind car ${pass.target[Object.keys(pass.asks)[0]] ?? "?"}, not overtaking` };
  for (const m of run.moves[c.id] || []) if (m.pass && tt >= m.t0 - 0.05 && tt <= m.t1 + 0.05)
    return m.pass === "out" ? { cls: "warn", text: `pulling out into the oncoming lane to overtake car ${pass.target[c.id] ?? "?"}` }
                            : { cls: "ok", text: `past car ${pass.target[c.id] ?? "?"}: pulling back into ${laneName(run, m.to)}` };
  const out = (run.moves[c.id] || []).find(m => m.pass === "out" && tt > m.t1);
  const back = (run.moves[c.id] || []).find(m => m.pass === "back" && tt > m.t0);
  if (out && !back && !c.crashed) return { cls: "warn", text: `overtaking car ${pass.target[c.id] ?? "?"} in the oncoming lane` +
    (recentIn(pass.asks[c.id], 0.6) ? ": telling the oncoming lane through Relay" : "") };
  if (recentIn(pass.asks[c.id], 0.6)) {
    const who = Object.entries(pass.answers).filter(([, ts]) => recentIn(ts, 1.0)).map(([id]) => +id);
    return { cls: "mnv", text: who.length ? `wants to overtake: asked the oncoming lane through Relay; ${ids(who)} answered ` +
      `"coming towards you", so it waits` : "wants to overtake: asked the oncoming lane through Relay; no answer, waits for its own lidar" };
  }
  if (recentIn(pass.answers[c.id], 0.6)) {
    const a = Object.keys(pass.asks)[0] ?? "?";
    return { cls: "mnv", text: `coming the other way: tells car ${a} through Relay "I'm in that lane", so it won't pull out` };
  }
  for (const m of run.moves[c.id] || [])
    if (tt >= m.t0 - 0.05 && tt <= m.t1 + 0.05)
      return { cls: "warn", text: m.swerve ? `can't stop in time: swerving onto ${laneName(run, m.to)}`
        : `changing into ${laneName(run, m.to)}` + (mnv.asker.has(c.id) ? ": its own lidar sees the gap" : "") };
  const sends = mnv.sends[c.id] || [], recent = sends.some(s => s <= tt && tt - s < 0.6);
  if (!recent) return null;
  if (mnv.asker.has(c.id)) return { cls: "mnv",
    text: `asking the cars in ${laneName(run, mnv.askedFor[c.id])} through Relay to make a gap; moves only when its own lidar sees one` };
  const who = [...mnv.asker].filter(a => mnv.firstAsk[a] <= tt).sort((x, y) => x - y);
  return { cls: "mnv", text: `helping ${who.length > 1 ? "cars " + who.join(" and ") : "car " + (who[0] ?? "?")} change lane: ` +
    (c.a < -0.3 ? "slowing down to open a gap" : c.a > 0.3 ? "speeding up to open a gap" : "answering through Relay") };
}
function signalAt(run, id, tt) {
  for (const s of run.signals[id] || []) if (tt >= s.t0 && tt <= s.t1) return s.side;
  return 0;
}
function firstHazardOrigin(run) {
  if (run._fho !== undefined) return run._fho;
  for (const f of run.frames) for (const r of f.radio || [])
    if (r.env && r.env.type === 1 && r.env.hops === 0 && !(r.env.hz && r.env.hz.kind === 6)) return (run._fho = r.from);
  return (run._fho = null);
}
function decodeEnv(hex) {
  if (!hex || hex.length < 76) return null;
  const b = new Uint8Array(hex.match(/../g).map(h => parseInt(h, 16)));
  const v = new DataView(b.buffer);
  if (v.getUint16(0, true) !== 0x5952) return null;
  const e = { urgency: b[3], type: v.getUint16(4, true), origin: v.getUint32(8, true),
              msg: v.getUint32(12, true), sender: v.getUint32(16, true), hops: b[20], hopLimit: b[21] };
  // newer logs keep the start of a manoeuvre message: op, what, from lane, to lane, nonce
  if (e.type === 1 && b.length >= 54) e.hz = { kind: b[42], severity: b[43], gap: v.getUint16(44, true) / 10, lanes: b[50] };
  if (e.type === 3 && b.length >= 50) e.mnv = { op: b[42], what: b[43], from: b[44], to: b[45], nonce: v.getUint32(46, true) };
  if (e.mnv && b.length >= 54) { e.mnv.speed = v.getUint16(50, true) / 100; e.mnv.arg = v.getUint16(52, true) / 10; }
  return e;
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
