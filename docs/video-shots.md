# Video shot list

Each shot below says what to open or run, what to show and how long it lasts. The voice-over
is in [submission.md](submission.md); its timings match this list (2:46 in all, under the
3-minute limit). Every screen is this project's own: replay pages, cards and terminals. No
music, no logos.

## Before recording

1. Boot the cars and deploy once, so builds are warm:
   ```bash
   ./fleet/fleet.sh up 8
   ```
   ```bash
   ./fleet/run.sh --deploy
   ```
2. Serve the pages (leave it running in its own terminal):
   ```bash
   ./demo.sh replay
   ```
   All links below assume it, at `http://127.0.0.1:8090`.
3. Browser: full screen (⌃⌘F in Safari or Chrome), window 1440 px wide or more, zoom 100%.
   Close other tabs; no bookmarks bar.
4. Terminal: a dark theme, font 18–20 pt, window about 120 × 32. Clear it before each take.
5. Recording: macOS screen recording (⇧⌘5), "Record selected portion" set to the browser or
   terminal window. Record each shot separately and cut them together.
6. Keep the Mac otherwise idle: the cars' timing is real.

## Shots

| # | Time | Length | Open or run | What to show |
|---|---|---|---|---|
| 1 | 0:00 | 12 s | `http://127.0.0.1:8090/viz/3d.html?a=sample/without-relay.jsonl&la=Without%20Relay&car=5` | Chase camera behind car 5, fog on. Press Play (Space) and let it run: the truck comes out of the fog too late and the cars pile in. Stop on "8 of 8 crashed". |
| 2 | 0:12 | 15 s | `http://127.0.0.1:8090/viz/cards.html?c=late&hint=0` | Title card, still. |
| 3 | 0:27 | 18 s | same page, press → (card `api`) | The API and what Relay does. Still; optionally a slow zoom in the edit. |
| 4 | 0:45 | 13 s | press → (card `gaps`) | The gap-matching diagram. Still. |
| 5 | 0:58 | 22 s | Terminal A: `tools/video-shot.sh fleet` (8 cars boot, "fleet up in 12 s"). Terminal B: `./demo.sh` (fog pile-up, about 3 minutes) and, while it runs, terminal A: `tools/video-shot.sh pidin`. Then the replay page `./demo.sh` prints. | Cut: the 8 cars booting (4 s) → `pidin` on car 1: relayd, carlink, driver and their thread priorities (5 s) → the replay page with both panels at the end, "8 of 8" above, "1 of 8" below (13 s). Speed the terminal up in the edit. |
| 6 | 1:20 | 35 s | `./demo.sh busy` (about 4 minutes; record it, speed it up in the edit) | The two trace reports. Zoom on these lines in each: "relayd's request thread ran at: priority … 30" (QNX as designed) vs "priority 10" (inheritance off); "longest wait for the CPU … 0.132 ms" vs "400.043 ms (CPU held by maker_a/maker_a-busy)"; "held up inside QNX by relayd waiting for the CPU: 0" vs "32". End on the results table row from `README.md` for crash everything, or run `./demo.sh replay-chaos` and show "1 of 8". |
| 7a | 1:55 | 12 s | `http://127.0.0.1:8090/viz/3d.html?a=sample/overtake-without-relay.jsonl&b=sample/overtake-with-relay.jsonl&la=Overtaking%20in%20fog%2C%20lidar%20alone&lb=Overtaking%20in%20fog%2C%20asking%20through%20Relay&car=2&t=0.5` | Chase camera behind car 2. Play: above, car 2 pulls out and headlights come out of the fog; below, blue rings and "cars 3, 4 and 5 answer: I'm in that lane", car 2 waits. |
| 7b | 2:07 | 11 s | `http://127.0.0.1:8090/viz/3d.html?a=sample/pothole-without-relay.jsonl&b=sample/pothole-with-relay.jsonl&la=Pothole%20under%20water%2C%20no%20Relay&lb=Pothole%20under%20water%2C%20with%20Relay&car=2&t=6` | Chase camera behind car 2. Play: car 1 hits the pothole at 80; above, car 2 hits it at 80 too; below, car 2 slows and crosses at 30. |
| 8 | 2:18 | 15 s | `tools/video-shot.sh selftest`, then `tools/video-shot.sh forge` (about 1 minute; speed up) | "send works again 12 ms after relayd was killed"; then "no signing: cars braking hard for nothing: 5" and "signing ON: 0 … forged messages dropped: 134" (numbers vary a little per run). |
| 9 | 2:33 | 13 s | `http://127.0.0.1:8090/viz/cards.html?c=end&hint=0&repo=github.com/YOU/relay` | End card with the results and the repository link (set `repo=` once the repository is public). |

Spare card, if shot 7 feels too busy on screen: `cards.html?c=more` (overtaking, pothole and
merge results in one table).

## In the 3D page

Space plays and pauses, ← → step, C / D / O switch chase, driver's seat and overview, 1–8
pick the car to follow, F toggles fog, B shows beacons. URL options: `t=SECONDS` start
time, `car=N` car to follow, `cam=driver` or `cam=drone`, `la=` / `lb=` panel titles; give
only `a=` for one panel.

## Checked on Dec 6 (8 QNX cars)

- `demo.sh busy`: priority 30 vs 10, longest CPU wait 0.132 ms vs 400.043 ms, driver held
  up by relayd 0 vs 32 times. 1 crash each way in that run (the results table, over 3 runs,
  has 1 and 2).
- `video-shot.sh selftest`: all passed, "send works again 12 ms after relayd was killed".
- `video-shot.sh forge`: no signing, 5 cars braked hard for nothing; signing on, 0 cars,
  134 forged messages dropped.
- `video-shot.sh pidin` during a run: relayd's thread 1 at priority 30 (inherited from the
  driver), relay-rx 45, relay-sense 25, relay-txq 22; Maker A at 12 and 20.
