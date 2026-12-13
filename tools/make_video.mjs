#!/usr/bin/env node
/* Renders one of the films in viz/video to an mp4. No npm packages: Node 22, Google Chrome,
 * ffmpeg and (for the stand-in voice) the Mac's `say`.
 *
 *   node tools/make_video.mjs 1            # viz/video/v1.js -> video/relay-1-architecture.mp4
 *   node tools/make_video.mjs 2 --fps 30
 *   node tools/make_video.mjs 1 --audio-only     # narration and timeline only
 *   node tools/make_video.mjs 1 --from 20 --to 30 --out /tmp/part.mp4   # a part, for checking
 *
 * Narration: if viz/video/voice/vN.mp3 and vN.cuts.json exist (one recording of the whole script,
 * and where each scene ends in it, from tools/split_voice.mjs), the scenes follow that recording.
 * Otherwise each scene's `say` text is spoken by `say -v VOICE` (--say forces this). The length of
 * each scene follows its narration, and is written to viz/video/vN.timeline.json for the page. */
import { spawn, execFileSync } from "node:child_process";
import { createServer } from "node:http";
import { readFileSync, writeFileSync, existsSync, mkdirSync, mkdtempSync, rmSync, createReadStream, statSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, dirname, extname, normalize } from "node:path";
import { fileURLToPath } from "node:url";
import vm from "node:vm";

const ROOT = join(dirname(fileURLToPath(import.meta.url)), "..");
const args = process.argv.slice(2);
const V = args.find(a => /^[0-9a-z]+$/.test(a) && !args[args.indexOf(a) - 1]?.startsWith("--")) || "1";   /* film name: 1, 2, 3, or another viz/video/vNAME.js */
const opt = (name, def) => { const i = args.indexOf("--" + name); return i < 0 ? def : args[i + 1]; };
const FPS = +opt("fps", 30), VOICE = opt("voice", "Daniel"), RATE = opt("rate", "172");
const LEAD = 0.3;                                   /* silence before each scene's narration */
const NAMES = { 1: "relay-1-architecture", 2: "relay-2-building-on-relay", 3: "relay-3-demos-and-setup" };
const OUT = opt("out", join(ROOT, "video", `${NAMES[V] || "relay-" + V}.mp4`));
const CHROME = process.env.CHROME || "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome";

const sh = (cmd, a) => execFileSync(cmd, a, { stdio: ["ignore", "pipe", "pipe"] }).toString();
const probe = f => +sh("ffprobe", ["-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", f]);

/* ---------- 1. the scenes ---------- */
const box = { window: {} };
vm.runInNewContext(readFileSync(join(ROOT, "viz/video", `v${V}.js`), "utf8"), box);
const FILM = box.window.FILM;

/* ---------- 2. narration and timeline ---------- */
const work = join(ROOT, "viz/video/.build", "v" + V);
mkdirSync(work, { recursive: true });
mkdirSync(dirname(OUT), { recursive: true });
/* how to say what the screen spells */
const spoken = s => s.replace(/\bQNX\b/g, "Q N X").replace(/\bresmgr\b/g, "resource manager").replace(/\brelayd\b/g, "relay D")
  .replace(/\bCarlink\b/g, "Car link").replace(/\bGPS\b/g, "G P S").replace(/\bCPU(s?)\b/g, "C P U$1").replace(/\bAPI\b/g, "A P I");
const timeline = [], parts = [];
const cutsFile = join(ROOT, "viz/video/voice", `v${V}.cuts.json`), wholeFile = join(ROOT, "viz/video/voice", `v${V}.mp3`);
const whole = !args.includes("--say") && existsSync(cutsFile) && existsSync(wholeFile);
const track = join(work, "narration.wav");
const sentences = say => (say.match(/[^.!?]+[.!?]+["”]?\s*|[^.!?]+$/g) || [say]).map(x => x.trim());
if (FILM.silent) {
  /* no narration: each scene lasts its `secs`, and the captions carry the story */
  FILM.scenes.forEach(sc => timeline.push({ voice: (sc.secs || 8) - 1.2, dur: sc.secs || 8, lead: 0.3, given: true }));
  const len = timeline.reduce((x, s) => x + s.dur, 0);
  sh("ffmpeg", ["-y", "-v", "error", "-f", "lavfi", "-i", "anullsrc=r=48000:cl=stereo", "-t", len.toFixed(4), track]);
} else if (whole) {
  /* one continuous recording (tools/split_voice.mjs found where each scene ends in it) */
  const cuts = JSON.parse(readFileSync(cutsFile, "utf8")), TAIL = 1.2, fr = t => Math.round(t * FPS) / FPS;
  if (cuts.scenes.length !== FILM.scenes.length) throw new Error(`${cutsFile} has ${cuts.scenes.length} scenes, the film ${FILM.scenes.length}: run tools/split_voice.mjs again`);
  cuts.scenes.forEach((c, i) => {
    const last = i === cuts.scenes.length - 1, a = fr(c.start), b = last ? fr(cuts.length + TAIL) : fr(c.end);
    /* when each sentence ends, in seconds from the scene's start; a sentence that ran into the next one gets its share by length */
    const st = sentences(FILM.scenes[i].say), ends = c.ends.map(e => e === null ? null : e - a);
    for (let k = 0; k < ends.length; k++) if (ends[k] === null) {
      let n = k; while (n < ends.length && ends[n] === null) n++;
      const t0 = k ? ends[k - 1] : 0, t1 = n < ends.length ? ends[n] : b - a, len = st.slice(k, n + 1).reduce((x, y) => x + y.length, 0);
      let acc = 0; for (let q = k; q < n; q++) { acc += st[q].length; ends[q] = t0 + (t1 - t0) * acc / len; }
    }
    timeline.push({ voice: b - a, dur: +(b - a).toFixed(5), lead: 0, given: true, ends: ends.map(e => +e.toFixed(3)) });
  });
  const len = timeline.reduce((x, s) => x + s.dur, 0);
  sh("ffmpeg", ["-y", "-v", "error", "-i", wholeFile, "-af", "apad", "-t", len.toFixed(4), "-ar", "48000", "-ac", "2", track]);
} else {
FILM.scenes.forEach((sc, i) => {
  const nn = String(i + 1).padStart(2, "0");
  const given = ["mp3", "wav", "m4a"].map(e => join(ROOT, "viz/video/voice", "v" + V, `${nn}.${e}`)).find(existsSync);
  let src = given;
  if (!src) {
    src = join(work, `${nn}.aiff`);
    const txt = join(work, `${nn}.txt`), text = spoken(sc.say || "");
    if (!existsSync(src) || !existsSync(txt) || readFileSync(txt, "utf8") !== text + VOICE + RATE) {
      sh("say", ["-v", VOICE, "-r", RATE, "-o", src, text]);
      writeFileSync(txt, text + VOICE + RATE);
    }
  }
  const voice = probe(src);
  const dur = Math.round(Math.max(sc.min || 3, LEAD + voice + (sc.pad ?? 0.7)) * FPS) / FPS;
  timeline.push({ voice, dur, lead: LEAD, given: !!given });
  const wav = join(work, `${nn}.wav`);
  sh("ffmpeg", ["-y", "-v", "error", "-i", src, "-af", `adelay=${LEAD * 1000}:all=1,apad`, "-t", dur.toFixed(4), "-ar", "48000", "-ac", "2", wav]);
  parts.push(wav);
});
const list = join(work, "list.txt");
writeFileSync(list, parts.map(p => `file '${p}'`).join("\n"));
sh("ffmpeg", ["-y", "-v", "error", "-f", "concat", "-safe", "0", "-i", list, "-c", "copy", track]);
}
writeFileSync(join(ROOT, "viz/video", `v${V}.timeline.json`), JSON.stringify(timeline, null, 1));
const total = timeline.reduce((a, s) => a + s.dur, 0);
console.log(`video ${V}: ${FILM.scenes.length} scenes, ${total.toFixed(1)} s (${Math.floor(total / 60)}:${String(Math.round(total % 60)).padStart(2, "0")}), ` +
  (whole ? "voice: the recording in viz/video/voice" : `voice: ${timeline.filter(t => t.given).length} given, ${timeline.filter(t => !t.given).length} by say -v ${VOICE}`));
if (args.includes("--audio-only")) process.exit(0);

/* ---------- 3. a web server for the pages ---------- */
const TYPES = { ".html": "text/html", ".js": "text/javascript", ".json": "application/json", ".jsonl": "text/plain", ".css": "text/css", ".c": "text/plain", ".h": "text/plain" };
const server = createServer((req, res) => {
  const p = normalize(join(ROOT, decodeURIComponent(req.url.split("?")[0])));
  if (!p.startsWith(ROOT) || !existsSync(p) || !statSync(p).isFile()) { res.writeHead(404); res.end(); return; }
  res.writeHead(200, { "content-type": TYPES[extname(p)] || "text/plain", "cache-control": "no-store" });
  createReadStream(p).pipe(res);
});
await new Promise(r => server.listen(0, "127.0.0.1", r));
const port = server.address().port;

/* ---------- 4. Chrome, driven through its DevTools protocol ---------- */
const profile = mkdtempSync(join(tmpdir(), "relay-film-"));
const chrome = spawn(CHROME, ["--headless=new", "--remote-debugging-port=0", `--user-data-dir=${profile}`, "--window-size=1920,1080",
  "--hide-scrollbars", "--mute-audio", "--no-first-run", "--force-device-scale-factor=1", "--enable-webgl", "--ignore-gpu-blocklist", "about:blank"],
  { stdio: ["ignore", "ignore", "pipe"] });
const wsBase = await new Promise((res, rej) => {
  let buf = ""; chrome.stderr.on("data", d => { buf += d; const m = buf.match(/DevTools listening on (ws:\/\/[^\s]+)/); if (m) res(m[1]); });
  setTimeout(() => rej(new Error("Chrome did not start")), 20000);
});
const dport = new URL(wsBase).port;
const targets = await (await fetch(`http://127.0.0.1:${dport}/json/list`)).json();
const ws = new WebSocket(targets.find(t => t.type === "page").webSocketDebuggerUrl);
await new Promise(r => ws.addEventListener("open", r));
let seq = 0; const waiting = new Map();
ws.addEventListener("message", e => { const m = JSON.parse(e.data); if (m.id && waiting.has(m.id)) { const [ok, bad] = waiting.get(m.id); waiting.delete(m.id); m.error ? bad(new Error(m.error.message)) : ok(m.result); } });
const cdp = (method, params = {}) => new Promise((ok, bad) => { const id = ++seq; waiting.set(id, [ok, bad]); ws.send(JSON.stringify({ id, method, params })); });
const js = async expr => { const r = await cdp("Runtime.evaluate", { expression: expr, awaitPromise: true, returnByValue: true }); if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text); return r.result.value; };
const sleep = ms => new Promise(r => setTimeout(r, ms));

let ff;
try {
  await cdp("Emulation.setDeviceMetricsOverride", { width: 1920, height: 1080, deviceScaleFactor: 1, mobile: false });
  await cdp("Page.enable");
  await cdp("Page.navigate", { url: `http://127.0.0.1:${port}/viz/video/film.html?v=${V}&capture=1` });
  for (let i = 0; i < 200 && !(await js("!!(window.film && window.film.ready)")); i++) await sleep(100);
  const pageTotal = await js("film.total");
  if (Math.abs(pageTotal - total) > 0.05) throw new Error(`the page's length ${pageTotal} differs from the narration's ${total}`);

  if (opt("stills")) {                     /* one picture per scene, for checking */
    const dir = opt("stills"), at = +opt("at", 0.85); mkdirSync(dir, { recursive: true });
    const sc = await js("film.scenes.map(s => [s.start, s.dur])");
    for (let i = 0; i < sc.length; i++) {
      const t = sc[i][0] + sc[i][1] * at;
      await js(`film.seek(${t})`); await sleep(400); await js(`film.seek(${t})`);
      const shot = await cdp("Page.captureScreenshot", { format: "jpeg", quality: 80 });
      writeFileSync(join(dir, `v${V}-${String(i + 1).padStart(2, "0")}.jpg`), Buffer.from(shot.data, "base64"));
    }
    console.log("stills in " + dir);
    throw { quiet: true };
  }
  const from = +opt("from", 0), to = Math.min(+opt("to", total), total);
  const n0 = Math.round(from * FPS), n1 = Math.round(to * FPS);
  const audio = from > 0 || to < total ? ["-ss", String(from), "-t", String(to - from), "-i", track] : ["-i", track];
  ff = spawn("ffmpeg", ["-y", "-v", "error", "-f", "image2pipe", "-c:v", "mjpeg", "-framerate", String(FPS), "-i", "-", ...audio,
    "-c:v", "libx264", "-preset", "medium", "-crf", "18", "-pix_fmt", "yuv420p", ...(FILM.silent ? [] : ["-af", "loudnorm=I=-16:TP=-1.5:LRA=11"]), "-ar", "48000", "-c:a", "aac", "-b:a", "192k", "-movflags", "+faststart", "-shortest", OUT],
    { stdio: ["pipe", "inherit", "inherit"] });
  const done = new Promise((res, rej) => ff.on("close", c => c ? rej(new Error("ffmpeg failed")) : res()));
  const started = Date.now();
  let scene = -1;
  for (let n = n0; n < n1; n++) {
    const t = (n + 0.5) / FPS;
    const cur = await js(`film.seek(${t}).then(() => film.cur)`);
    if (cur !== scene) { scene = cur; await sleep(250); await js(`film.seek(${t})`); }   /* let a new scene's fonts and 3D views settle */
    const shot = await cdp("Page.captureScreenshot", { format: "jpeg", quality: 93, optimizeForSpeed: true });
    if (!ff.stdin.write(Buffer.from(shot.data, "base64"))) await new Promise(r => ff.stdin.once("drain", r));
    if ((n - n0) % (FPS * 10) === 0) process.stdout.write(`\r  ${t.toFixed(0)} / ${to.toFixed(0)} s, scene ${cur + 1}, ${((Date.now() - started) / 1000).toFixed(0)} s elapsed   `);
  }
  ff.stdin.end();
  await done;
  console.log(`\nwrote ${OUT} (${probe(OUT).toFixed(1)} s, ${(statSync(OUT).size / 1e6).toFixed(1)} MB)`);
} catch (e) { if (!e.quiet) throw e; } finally {
  try { ws.close(); } catch (e) {}
  chrome.kill();
  server.close();
  await sleep(300);
  try { rmSync(profile, { recursive: true, force: true }); } catch (e) {}
}
