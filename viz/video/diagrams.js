/* Animated diagrams for the film pages (film.html). Each returns { html, update? };
 * elements with data-at="p" fade in when the scene's progress reaches p. Stage: 1920 x 860. */
const C = { red: "#ff5a4f", amber: "#ffb020", green: "#3ddc84", blue: "#5fd4ff", violet: "#b69cff",
            line: "#2a3442", panel: "#141a22", panel2: "#1a2230", text: "#eef1f5", muted: "#93a0b3" };
const at = a => a === undefined ? "" : ` data-at="${a}"`;
function box(x, y, w, h, title, sub, o = {}) {
  const col = o.col || C.line, subs = [].concat(sub || []);
  return `<g${at(o.at)}${o.until ? ` data-until="${o.until}"` : ""}>
    <rect x="${x}" y="${y}" width="${w}" height="${h}" rx="${o.rx ?? 16}" fill="${o.fill || C.panel}" stroke="${col}" stroke-width="${o.sw || 2.5}"/>
    <text x="${x + (o.center ? w / 2 : 22)}" y="${y + (o.ty || 42)}" font-size="${o.fs || 30}" font-weight="800" fill="${o.tcol || C.text}" ${o.center ? 'text-anchor="middle"' : ""}>${title}</text>
    ${subs.map((s, i) => `<text x="${x + (o.center ? w / 2 : 22)}" y="${y + (o.ty || 42) + 36 + i * 32}" font-size="${o.ss || 23}" fill="${o.scol || C.muted}" ${o.center ? 'text-anchor="middle"' : ""} class="${o.mono ? "mono" : ""}">${s}</text>`).join("")}
  </g>`;
}
function arrow(x1, y1, x2, y2, o = {}) {
  const col = o.col || C.muted, id = "ah" + col.replace("#", "");
  const mx = (x1 + x2) / 2, my = (y1 + y2) / 2;
  return `<g${at(o.at)}${o.until ? ` data-until="${o.until}"` : ""}>
    <defs><marker id="${id}" viewBox="0 0 10 10" refX="8.5" refY="5" markerWidth="7" markerHeight="7" orient="auto-start-reverse"><path d="M0,0 L10,5 L0,10 z" fill="${col}"/></marker></defs>
    <line x1="${x1}" y1="${y1}" x2="${x2}" y2="${y2}" stroke="${col}" stroke-width="${o.sw || 4}" ${o.dash ? 'stroke-dasharray="10 9"' : ""} marker-end="url(#${id})" ${o.both ? `marker-start="url(#${id})"` : ""}/>
    ${o.label ? `<text x="${mx + (o.lx || 0)}" y="${my + (o.ly ?? -14)}" font-size="${o.fs || 24}" font-weight="600" fill="${o.lcol || col}" text-anchor="${o.anchor || "middle"}">${o.label}</text>` : ""}
  </g>`;
}
const txt = (x, y, s, o = {}) => `<text${at(o.at)}${o.until ? ` data-until="${o.until}"` : ""} x="${x}" y="${y}" font-size="${o.fs || 26}" font-weight="${o.fw || 500}" fill="${o.col || C.text}" text-anchor="${o.anchor || "start"}" class="${o.mono ? "mono" : ""}">${s}</text>`;
function car(x, y, label, o = {}) {
  const col = o.col || "#cfd6e1";
  return `<g${at(o.at)} ${o.id ? `id="${o.id}"` : ""}>
    <rect x="${x - 62}" y="${y - 30}" width="124" height="60" rx="16" fill="${o.fill || "#243044"}" stroke="${col}" stroke-width="3"/>
    <rect x="${x + 18}" y="${y - 22}" width="26" height="44" rx="7" fill="#0b0e13" opacity=".7"/>
    <text x="${x - 14}" y="${y + 10}" font-size="26" font-weight="800" fill="${col}" text-anchor="middle">${label}</text>
  </g>`;
}
const svg = inner => `<svg viewBox="0 0 1920 860" width="1920" height="860" xmlns="http://www.w3.org/2000/svg">${inner}</svg>`;
const road = (y, o = {}) => `<rect x="60" y="${y - 62}" width="1800" height="124" rx="14" fill="#10151c" stroke="${C.line}"/>
  <line x1="80" y1="${y}" x2="1840" y2="${y}" stroke="#3a4658" stroke-width="3" stroke-dasharray="34 30" opacity="${o.centre ? 1 : 0}"/>`;

const DIAGRAMS = {
  /* video 1: what runs on one car */
  arch() {
    return { html: svg(`
      ${txt(110, 62, "One car: a QNX 8.0 computer", { fs: 44, fw: 800, at: 0 })}
      <rect data-at="0" x="96" y="92" width="1290" height="700" rx="26" fill="none" stroke="${C.line}" stroke-width="3" stroke-dasharray="6 10"/>
      ${box(130, 640, 1222, 124, "carlink &nbsp;·&nbsp; the car's hardware, as QNX devices", ["/dev/vehicle/sense &nbsp;&nbsp; /dev/vehicle/lidar &nbsp;&nbsp; /dev/vehicle/control &nbsp;&nbsp; /dev/radio"], { at: 0.06, mono: true, ss: 24 })}
      ${box(130, 400, 1222, 196, "relayd &nbsp;·&nbsp; Relay, a resource manager at /dev/relay", [], { at: 0.24, col: C.blue, fill: "#12202b" })}
      ${[["radio-rx", "priority 45", "receive, check, pass on"], ["sensing", "priority 25", "lidar gaps, 10 beacons/s"], ["send queue", "priority 22", "normal and bulk data"], ["requests", "the caller's priority", "safety sent inside write()"]].map((b, i) =>
        box(152 + i * 298, 462, 282, 116, b[0], [b[1], b[2]], { at: 0.3 + i * 0.045, fs: 26, ss: 21, ty: 36, col: i === 3 ? C.red : C.line, fill: C.panel2, tcol: i === 3 ? C.red : C.text })).join("")}
      ${arrow(741, 636, 741, 602, { at: 0.24, both: true, col: C.blue })}
      ${box(130, 316, 1222, 60, "librelay &nbsp;·&nbsp; relay_open &nbsp; relay_send &nbsp; relay_recv &nbsp; relay_request_* &nbsp; relay_group_*", [], { at: 0.5, col: C.violet, fs: 27, ty: 40, mono: true })}
      ${box(130, 124, 430, 164, "Driving + ChainBreak", ["decision layer: rules", "priority 30 &nbsp;·&nbsp; root"], { at: 0.6, col: C.green })}
      ${box(580, 124, 236, 164, "Risk advisor", ["neural network", "own process · 12"], { at: 0.66, col: C.amber })}
      ${box(836, 124, 250, 164, "Maker A's app", ["ordinary user", "priority 12 / 20"], { at: 0.72 })}
      ${box(1106, 124, 246, 164, "convoy", ["private groups", "ordinary user"], { at: 0.76 })}
      ${arrow(345, 292, 345, 312, { at: 0.6, col: C.green })}${arrow(961, 292, 961, 312, { at: 0.72 })}${arrow(1229, 292, 1229, 312, { at: 0.76 })}
      ${arrow(560, 180, 580, 180, { at: 0.66, col: C.amber, both: true })}
      ${box(1450, 124, 390, 250, "Other cars", ["the same software", "radio: about 300 m", "warnings hop car to car"], { at: 0.84, col: C.red })}
      ${arrow(1356, 700, 1640, 380, { at: 0.84, col: C.red, both: true, label: "radio", lx: 70, ly: 10 })}
      ${box(1450, 560, 390, 204, "Test bench", ["8 QNX virtual machines", "a simulator plays the road,", "the fog and the radio"], { at: 0.92 })}
    `) };
  },

  /* video 1: three urgencies */
  queues() {
    const lane = (y, name, who, col, a) => `
      <g${at(a)}><rect x="430" y="${y - 44}" width="900" height="88" rx="14" fill="${C.panel}" stroke="${col}" stroke-width="2.5"/>
      ${txt(110, y - 4, name, { fs: 34, fw: 800, col })}${txt(110, y + 30, who, { fs: 22, col: C.muted })}</g>`;
    return { html: svg(`
      ${txt(110, 70, "Three urgencies, one radio", { fs: 44, fw: 800, at: 0 })}
      ${lane(250, "SAFETY", "safety apps only (QNX ability)", C.red, 0.05)}
      ${lane(420, "NORMAL", "any app · 100 frames/s", C.blue, 0.25)}
      ${lane(590, "BULK", "any app · 50 frames/s, last", C.muted, 0.4)}
      ${box(1500, 190, 300, 460, "radio", ["/dev/radio"], { at: 0.05, center: true, ty: 230, fs: 40 })}
      ${arrow(1336, 250, 1494, 300, { at: 0.05, col: C.red })}${arrow(1336, 420, 1494, 420, { at: 0.25, col: C.blue })}${arrow(1336, 590, 1494, 540, { at: 0.4, col: C.muted })}
      <g id="toks"></g>
      ${txt(430, 172, "sent at once, inside the app's write(), at the app's priority", { fs: 26, col: C.red, at: 0.12 })}
      ${txt(430, 706, "map tiles wait here; they can never be in front of a warning", { fs: 26, col: C.muted, at: 0.5 })}
      ${box(110, 742, 1690, 88, "Measured on the cars: a safety send takes under 0.5 ms while an app floods the radio and burns the CPU", [], { at: 0.7, fs: 28, ty: 54, col: C.green, tcol: C.green })}
    `), update(el, p, t) {
      const g = el.querySelector("#toks"); let h = "";
      const n = Math.floor(t * 3);
      for (let i = 0; i < 9; i++) {                     /* bulk: slow, queued */
        const x = 1290 - i * 92 + ((t * 30) % 92);
        if (p > 0.4 && x > 440 && x < 1290) h += `<rect x="${x - 34}" y="566" width="68" height="48" rx="8" fill="#3a4658"/>`;
      }
      for (let i = 0; i < 5; i++) {                     /* normal */
        const x = 1290 - i * 170 + ((t * 120) % 170);
        if (p > 0.25 && x > 440 && x < 1290) h += `<rect x="${x - 30}" y="396" width="60" height="48" rx="8" fill="${C.blue}" opacity=".8"/>`;
      }
      if (p > 0.12) {                                   /* safety: straight through, now and then */
        const ph = (t % 2.2) / 0.5;
        if (ph < 1) h += `<circle cx="${440 + ph * 880}" cy="250" r="22" fill="${C.red}"/><circle cx="${440 + ph * 880}" cy="250" r="${30 + ph * 14}" fill="none" stroke="${C.red}" stroke-width="3" opacity="${1 - ph}"/>`;
      }
      g.innerHTML = h; void n;
    } };
  },

  /* video 1: who is ahead, without GPS */
  gaps() {
    const xs = [1560, 1180, 690, 330], names = ["A", "B", "C", "D"], gaps = [18.4, 31.0, 14.2];
    let h = road(330);
    xs.forEach((x, i) => h += car(x, 330, names[i], { at: 0.02 + i * 0.02, col: i === 2 ? C.green : "#cfd6e1" }));
    gaps.forEach((g, i) => {
      const x1 = xs[i + 1] + 66, x2 = xs[i] - 66;
      h += `<g data-at="${0.16 + i * 0.07}"><line x1="${x1}" y1="250" x2="${x2}" y2="250" stroke="${C.amber}" stroke-width="4"/>
        <line x1="${x1}" y1="238" x2="${x1}" y2="262" stroke="${C.amber}" stroke-width="4"/><line x1="${x2}" y1="238" x2="${x2}" y2="262" stroke="${C.amber}" stroke-width="4"/>
        ${txt((x1 + x2) / 2, 236, g.toFixed(1) + " m", { fs: 30, fw: 800, col: C.amber, anchor: "middle" })}</g>`;
    });
    return { html: svg(`
      ${txt(110, 70, "Who is ahead of me? Lidar, not GPS", { fs: 44, fw: 800, at: 0 })}
      ${txt(1780, 176, "→ driving this way", { fs: 24, col: C.muted, anchor: "end", at: 0.02 })}
      ${h}
      ${box(110, 450, 830, 150, "B's beacon, 10 times a second", ["“behind me: 31.0 m &nbsp;&nbsp; ahead of me: 18.4 m”"], { at: 0.36, mono: true, ss: 27 })}
      ${box(980, 450, 830, 150, "C's own front lidar", ["“the car ahead of me is 31.0 m away”"], { at: 0.46, col: C.green, mono: true, ss: 27 })}
      ${txt(960, 660, "31.0 m = 31.0 m &nbsp;→&nbsp; that beacon came from the car directly ahead of me", { fs: 34, fw: 800, col: C.amber, anchor: "middle", at: 0.58 })}
      ${box(110, 706, 1700, 116, "Chaining the matches gives every message a place:", ["ahead or behind &nbsp;·&nbsp; how many metres &nbsp;·&nbsp; how many cars in between"], { at: 0.74, fs: 30, ss: 28, scol: C.text })}
    `) };
  },

  /* video 1: a warning hops car to car, tagged with a keyed hash */
  hops() {
    const xs = [1640, 1380, 1120, 860, 600, 340];
    let h = road(300);
    h += `<rect data-at="0" x="1770" y="262" width="70" height="76" rx="8" fill="#5b4636" stroke="${C.amber}" stroke-width="3"/>`;
    xs.forEach((x, i) => h += car(x, 300, String(i + 1)));
    return { html: svg(`
      ${txt(110, 70, "A warning hops down the line, checked at every step", { fs: 44, fw: 800, at: 0 })}
      ${h}<g id="rings"></g>
      ${box(110, 430, 1700, 96, "envelope, 42 bytes", ["type · urgency · origin id · message id · hops / hop limit · send time · lidar gaps · distance along the chain"], { at: 0.1, mono: true, ss: 22, fs: 26, ty: 36 })}
      ${box(110, 556, 540, 250, "Originator's tag", ["a keyed hash (HMAC-SHA256) over", "the parts no relay may change,", "and the send time:", "older than 1 s = replay, dropped"], { at: 0.3, col: C.green })}
      ${box(690, 556, 540, 250, "Hop tag", ["each car that passes it on", "adds a keyed hash of what it filled in:", "its gaps, the distance so far"], { at: 0.48, col: C.blue })}
      ${box(1270, 556, 540, 250, "Measured", ["forged warnings: 402 dropped", "replays: 393 dropped", "changed on the way: 743 dropped", "cars that reacted: 0"], { at: 0.66, col: C.red })}
      ${txt(110, 856, "These runs use one shared fleet key. Also built and tested: per-vehicle ECDSA P-256 keys and certificates (relayd -c),", { fs: 25, at: 0.8 })}
      ${txt(110, 892, "with revocation: the approach of IEEE 1609.2, not the standard itself. A car that lies is left to each car\'s own lidar.", { fs: 25, at: 0.8 })}
    `), update(el, p) {
      const g = el.querySelector("#rings"); let h = "";
      const k = clamp((p - 0.04) / 0.5, 0, 1) * (xs.length - 1);
      for (let i = 0; i < xs.length; i++) {
        if (k >= i) h += `<circle cx="${xs[i]}" cy="300" r="46" fill="none" stroke="${C.red}" stroke-width="5" opacity="${i === Math.floor(k) ? 1 : 0.35}"/>
          <text x="${xs[i]}" y="394" font-size="22" font-weight="700" fill="${C.green}" text-anchor="middle">${i ? "✓ hop " + i : "sees it"}</text>`;
      }
      const f = k - Math.floor(k);
      if (k < xs.length - 1) { const i = Math.floor(k); h += `<circle cx="${xs[i] + (xs[i + 1] - xs[i]) * f}" cy="300" r="14" fill="${C.red}"/>`; }
      g.innerHTML = h;
    } };
  },

  /* video 2: an exchange between an asking car and the answering cars */
  exchange(sc) {
    const rows = sc.rows, y0 = 250, dy = sc.dy || 92;
    return { html: svg(`
      ${txt(110, 70, sc.title, { fs: 44, fw: 800, at: 0 })}
      ${box(110, 110, 520, 84, sc.left, [], { at: 0, col: C.blue, center: true, ty: 54, fs: 32 })}
      ${box(1290, 110, 520, 84, sc.right, [], { at: 0, col: C.green, center: true, ty: 54, fs: 32 })}
      <line data-at="0" x1="370" y1="194" x2="370" y2="${y0 + rows.length * dy - 30}" stroke="${C.line}" stroke-width="3"/>
      <line data-at="0" x1="1550" y1="194" x2="1550" y2="${y0 + rows.length * dy - 30}" stroke="${C.line}" stroke-width="3"/>
      ${rows.map((r, i) => {
        const y = y0 + i * dy, col = r.col || (r.dir === ">" ? C.blue : C.green);
        if (r.dir === "-") return txt(960, y + 8, r.text, { fs: 28, fw: 600, col: r.col || C.amber, anchor: "middle", at: r.at });
        return arrow(r.dir === ">" ? 376 : 1544, y, r.dir === ">" ? 1544 : 376, y, { at: r.at, col, label: r.text, fs: 29, ly: -16 });
      }).join("")}
      ${sc.rule ? box(110, 750, 1700, 84, sc.rule, [], { at: sc.ruleAt ?? 0.85, col: C.amber, tcol: C.amber, center: true, ty: 54, fs: 31 }) : ""}
    `) };
  },

  /* video 2: rules and the advisor */
  decide() {
    return { html: svg(`
      ${txt(110, 70, "The decision layer: rules, and a small neural network", { fs: 44, fw: 800, at: 0 })}
      ${box(110, 130, 760, 440, "Driving program", ["priority 30"], { at: 0.03, col: C.green })}
      ${box(150, 250, 680, 280, "Rules &nbsp;·&nbsp; final say", ["never closer than it can stop from", "never faster than it can stop", "&nbsp;&nbsp;within what its lidar sees", "never brake hard with a car close behind"], { at: 0.1, fill: C.panel2, col: C.green, ss: 25 })}
      ${box(1150, 130, 660, 440, "Risk advisor", ["its own QNX process · priority 12"], { at: 0.25, col: C.amber })}
      ${box(1190, 250, 580, 280, "5 → 8 → 1 neural network", ["trained on the fleet's own runs:", "“will this end in a crash within 3 s?”", "answers: risk 0..1, and the", "fastest speed it rates safe"], { at: 0.32, fill: C.panel2, col: C.amber, ss: 25 })}
      ${arrow(876, 300, 1144, 300, { at: 0.44, col: C.blue, label: "MsgSend: the car's situation", fs: 23 })}
      ${arrow(1144, 420, 876, 420, { at: 0.5, col: C.amber, label: "reply: risk, safe speed", fs: 23 })}
      ${txt(1010, 372, "2 ms kernel timeout", { fs: 24, fw: 800, col: C.red, anchor: "middle", at: 0.56 })}
      ${box(110, 610, 540, 190, "Separate process", ["a bug in the model can't", "touch the driving code"], { at: 0.62 })}
      ${box(690, 610, 540, 190, "Priority inheritance", ["while it answers, QNX runs", "the advisor at priority 30"], { at: 0.72, col: C.blue })}
      ${box(1270, 610, 540, 190, "It can only add caution", ["late, wrong or dead:", "the rules decide alone"], { at: 0.82, col: C.amber, tcol: C.amber })}
    `) };
  },

  /* video 2: private groups */
  group() {
    const xs = [1620, 1300, 980, 660, 340], names = ["lead", "van", "?", "trailer", "last"];
    let h = road(250);
    xs.forEach((x, i) => h += car(x, 250, i === 2 ? "?" : String(i + 1), { col: i === 2 ? C.muted : C.violet, fill: i === 2 ? "#1c222c" : "#2a2444" })
      + txt(x, 348, names[i] === "?" ? "stranger" : names[i], { fs: 24, col: i === 2 ? C.muted : C.violet, anchor: "middle", fw: 700 }));
    return { html: svg(`
      ${txt(110, 70, "Pairing: a private convoy on the same radio", { fs: 44, fw: 800, at: 0 })}
      ${h}<g id="gl"></g>
      ${box(110, 410, 540, 230, "1 &nbsp; HELLO", ["a fresh public key (X25519)", "and a tag that proves", "“I know the convoy's code”"], { at: 0.12, col: C.violet })}
      ${box(690, 410, 540, 230, "2 &nbsp; KEY", ["each pair derives a shared key;", "each member hands over its", "own random sending key"], { at: 0.3, col: C.blue })}
      ${box(1270, 410, 540, 230, "3 &nbsp; DATA", ["AES-256-GCM, one copy for the", "group. No member id, no group", "id. A counter stops replays"], { at: 0.48, col: C.green })}
      ${box(110, 670, 830, 160, "The stranger in the middle", ["passes every message on · saw about 400 · opened 0"], { at: 0.66, ss: 26 })}
      ${box(980, 670, 830, 160, "Radar, with no position ever sent", ["lead: 83.6 m ahead, 2 cars between, 50 km/h"], { at: 0.8, col: C.amber, mono: true, ss: 25 })}
    `), update(el, p, t) {
      const g = el.querySelector("#gl"); let h = "";
      const mem = [0, 1, 3, 4];
      if (p > 0.12) {
        const col = p > 0.48 ? C.green : p > 0.3 ? C.blue : C.violet;
        const ph = (t * 0.9) % 1;
        mem.forEach((m, k) => {
          h += `<circle cx="${xs[m]}" cy="250" r="${48 + ph * 40}" fill="none" stroke="${col}" stroke-width="4" opacity="${(1 - ph) * (k === Math.floor(t * 0.9) % 4 ? 1 : 0.25)}"/>`;
        });
        h += `<path d="M ${xs[4]} 190 Q 980 60 ${xs[0]} 190" fill="none" stroke="${col}" stroke-width="3" stroke-dasharray="8 10" opacity=".7"/>`;
        if (p > 0.48) h += `<text x="${xs[2]}" y="172" font-size="34" text-anchor="middle" fill="${C.muted}">🔒</text>`;
      }
      g.innerHTML = h;
    } };
  },
};
