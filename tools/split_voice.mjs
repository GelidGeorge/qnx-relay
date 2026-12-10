#!/usr/bin/env node
/* Finds where each scene's narration ends in one recording of a film's whole narration.
 *
 *   node tools/split_voice.mjs 1 viz/video/voice/raw/v1-take1.mp3 [--near]
 *
 * The recording is the scenes' `say` texts read in order. The pauses in it are found with
 * ffmpeg's silencedetect and matched to the ends of the sentences: each sentence should last
 * about as long as its share of the letters, so a dynamic programme picks the assignment of
 * sentence ends to pauses that fits best. Writes viz/video/voice/vN.mp3 and vN.cuts.json, and prints, for each
 * scene, how well it fitted, so a bad match shows. */
import { execFileSync, spawnSync } from "node:child_process";
import { readFileSync, mkdirSync, writeFileSync, copyFileSync } from "node:fs";
import { join, dirname } from "node:path";
import { fileURLToPath } from "node:url";
import vm from "node:vm";

const ROOT = join(dirname(fileURLToPath(import.meta.url)), "..");
const [V, FILE] = process.argv.slice(2);
const ti = process.argv.indexOf("--tempo"), TEMPO = ti < 0 ? 1 : +process.argv[ti + 1];
const box = { window: {} };
vm.runInNewContext(readFileSync(join(ROOT, "viz/video", `v${V}.js`), "utf8"), box);
const scenes = box.window.FILM.scenes.map(s => s.say);

/* sentences, and which scene each one ends */
const sent = [];
scenes.forEach((say, si) => {
  const parts = say.match(/[^.!?]+[.!?]+["”]?\s*|[^.!?]+$/g) || [say];
  parts.forEach((p, k) => sent.push({ text: p.trim(), chars: p.trim().length + 6, scene: si, last: k === parts.length - 1 }));
});

const total = +execFileSync("ffprobe", ["-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", FILE]).toString();
const log = spawnSync("ffmpeg", ["-v", "info", "-i", FILE, "-af", "silencedetect=noise=-36dB:d=0.16", "-f", "null", "-"]).stderr.toString();
const sil = [];                                       /* [start, end] of each pause */
let st = null;
for (const l of log.split("\n")) {
  let m = l.match(/silence_start: ([\d.]+)/); if (m) st = +m[1];
  m = l.match(/silence_end: ([\d.]+)/); if (m && st !== null) { sil.push([st, +m[1]]); st = null; }
}
const lead = sil.length && sil[0][0] < 0.05 ? sil.shift()[1] : 0;                 /* silence before the first word */
if (st !== null) sil.push([st, total]);
if (!sil.length || sil[sil.length - 1][1] < total - 0.25) sil.push([total, total]);   /* the end is always a boundary */

/* cut points: 0 = start of speech, then each pause */
const P = [{ a: lead, b: lead, len: 9 }, ...sil.map(([a, b]) => ({ a, b, len: b - a }))];
const speech = P[P.length - 1].a - lead - sil.slice(0, -1).reduce((x, [a, b]) => x + (b - a), 0);
const rate = speech / sent.reduce((x, s) => x + s.chars, 0);        /* seconds of speech per letter */
const pre = [0]; for (const s of sil) pre.push(pre[pre.length - 1] + (s[1] - s[0]));
const spoken = (j0, j1) => (P[j1].a - P[j0].b) - (pre[j1 - 1] - pre[j0]);           /* speech between two cut points, without the pauses inside */

const N = sent.length, M = P.length - 1, INF = 1e9;
/* --end SCENE=SECONDS (repeatable): this scene's narration ends at the pause nearest that time,
 * for the rare place where the lengths alone pick the wrong pause */
const forced = {};
process.argv.forEach((a, n) => { if (a === "--end") { const [sc, t] = process.argv[n + 1].split("="); let best = 1; for (let j = 1; j <= M; j++) if (Math.abs(P[j].a - t) < Math.abs(P[best].a - t)) best = j; forced[sc - 1] = best; } });
const cost = Array.from({ length: N + 1 }, () => new Float64Array(M + 1).fill(INF)), back = Array.from({ length: N + 1 }, () => new Array(M + 1).fill(null));
cost[0][0] = 0;
for (let i = 1; i <= N; i++) for (let j = 1; j <= M; j++) {
  for (let di = 1; di <= 3 && di <= i; di++) for (let dj = 1; dj <= 6 && dj <= j; dj++) {
    const c0 = cost[i - di][j - dj]; if (c0 >= INF) continue;
    if (sent[i - 1].last && forced[sent[i - 1].scene] !== undefined && forced[sent[i - 1].scene] !== j) continue;
    let chars = 0, scenesCrossed = 0;
    for (let k = i - di; k < i; k++) { chars += sent[k].chars; if (k < i - 1 && sent[k].last) scenesCrossed++; }
    let skipped = 0; for (let k = j - dj + 1; k < j; k++) skipped += 0.15 + P[k].len;      /* pauses inside a sentence: short ones are cheap */
    const c = c0 + Math.abs(spoken(j - dj, j) - rate * chars) + 0.9 * (di - 1) + 4 * scenesCrossed + 0.5 * skipped - (sent[i - 1].last ? 2.5 : 0.4) * Math.min(P[j].len, 0.8);      /* a paragraph ends in a longer pause */
    if (c < cost[i][j]) { cost[i][j] = c; back[i][j] = [i - di, j - dj]; }
  }
}
if (cost[N][M] >= INF) { console.error("no match found"); process.exit(1); }
const endOf = new Array(N).fill(null);
for (let i = N, j = M; i > 0;) { const [pi, pj] = back[i][j]; endOf[i - 1] = j; for (let k = pi; k < i - 1; k++) endOf[k] = -1; i = pi; j = pj; }

/* One continuous recording: the scenes change where the narration does. Writes
 * viz/video/voice/vN.mp3 (the recording) and vN.cuts.json (where each scene and sentence ends). */
const dir = join(ROOT, "viz/video/voice");
mkdirSync(dir, { recursive: true });
let from = 0, k0 = 0, bad = 0;
const cuts = [];
scenes.forEach((say, si) => {
  const k1 = sent.findLastIndex(s => s.scene === si);
  const j = endOf[k1];
  if (j === -1 || j === null) { console.log(`scene ${si + 1}: NO PAUSE found at its end`); bad++; return; }
  const lastScene = si === scenes.length - 1;
  const to = lastScene ? total : Math.max(P[j].a + 0.05, P[j].b - 0.18);          /* the picture changes just before the next scene's first word */
  const chars = sent.slice(k0, k1 + 1).reduce((x, s) => x + s.chars, 0), jPrev = k0 ? endOf[k0 - 1] : 0;
  const got = spoken(jPrev, j), want = rate * chars;
  const ends = sent.slice(k0, k1 + 1).map((s, n) => { const e = endOf[k0 + n]; return e > 0 ? +(P[e].a + 0.12).toFixed(3) : null; });
  cuts.push({ start: +from.toFixed(3), end: +to.toFixed(3), ends });
  console.log(`scene ${String(si + 1).padStart(2)}: ${from.toFixed(2)}-${to.toFixed(2)} s  speech ${got.toFixed(1)} s, expected ${want.toFixed(1)} s (${got > want ? "+" : ""}${((got / want - 1) * 100).toFixed(0)}%)  pause after ${P[j].len.toFixed(2)} s  “…${sent[k1].text.slice(-28)}”`);
  if (process.argv.includes("--near")) console.log("      pauses near: " + P.filter(q => Math.abs(q.a - P[j].a) < 3.2 && q.len < 9).map(q => `${q.a.toFixed(2)}(${q.len.toFixed(2)})`).join(" "));
  from = to; k0 = k1 + 1;
});
if (bad) { console.error(`${bad} scenes not found; nothing written`); process.exit(1); }
copyFileSync(FILE, join(dir, `v${V}.mp3`));
writeFileSync(join(dir, `v${V}.cuts.json`), JSON.stringify({ from: FILE.split("/").pop(), length: total, scenes: cuts }, null, 1));
console.log(`${FILE}: ${total.toFixed(1)} s, ${sil.length} pauses, ${N} sentences, ${(1 / rate).toFixed(1)} letters a second, fit cost ${cost[N][M].toFixed(1)}`);
