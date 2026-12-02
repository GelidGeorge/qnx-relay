# Plan (updated Dec 2, 2026)

Hackathon: QNX Global Hackathon. Category **Automotive & Mobility**; bonus entries Best
Codelab / Tutorial and Best use of QNX-specific Technologies.
Deadline: Dec 15, 2026, 2:00 pm Eastern = Dec 16, 00:30 India time. Target submit: Dec 14.

**Direction (decided Dec 2):** Relay, the open car-to-car communication layer car makers
build on, is the product. ChainBreak (fog pile-up prevention) is the safety app that
proves it. The "why QNX" proof: a busy car maker's app can never delay a safety warning,
shown with QNX kernel traces. No object detection or overtaking: they would not show QNX.

## Done (Dec 1–2)

- [x] Fleet of 8 QNX 8.0 cars on one Mac (Apple Hypervisor, patched QEMU), 12 s boot
- [x] World simulator: physics, lidar in fog, shared radio channel (6 Mbit/s), crashes
- [x] carlink: the car's hardware as QNX resource managers
- [x] Relay (`/dev/relay`): envelope, urgency queues, multi-hop, duplicates, rotating ids,
      GPS-free ordering from lidar gaps, signing (HMAC-SHA256), experiment switches
- [x] librelay (C API, reconnect, kernel timeouts), message registry, developer guide
- [x] ChainBreak (slot stopping), Maker A example app (road reports, CPU hog, map flood)
- [x] relay_guard restart, relay_selftest, relay_spoof security test
- [x] Kernel-trace proof of priority inheritance (`tools/trace_report.py`)
- [x] Replay page, one-command demo, experiment runner, README, codelab, video script

## Remaining

| Date | Work | Who |
|---|---|---|
| Dec 3–4 | Review pass: README and docs read cold; fix anything unclear; GitHub repo (private) | Claude + you |
| Dec 5–6 | Polish the replay for the video (labels, 1080p layout); record terminal takes | Claude + you |
| Dec 7–9 | Record and edit the video (your voice-over), upload to YouTube (public) | You (Claude drafts) |
| Dec 10–11 | Devpost page: description, links, codelab URL; make the repo public | You (Claude drafts) |
| Dec 12–13 | Full rerun from a clean clone, as a judge would | Claude |
| Dec 14 | Submit | You |
| Dec 15 | Buffer | |

User-side items: join the hackathon on Devpost; YouTube channel; change the myQNX password.
