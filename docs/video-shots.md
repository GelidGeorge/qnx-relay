# The videos, and how they are made

The three videos are rendered from code, so every frame can be reproduced: scenes are data
(`viz/video/v1.js`, `v2.js`, `v3.js`), the page `viz/video/film.html` draws a frame for any
moment, and `tools/make_video.mjs` steps a headless Chrome through it and pipes the frames
to ffmpeg. One scene is a real screen recording (below); no editor, no music, no third-party logos.

| File | Length | What it shows |
|---|---|---|
| `video/relay-1-architecture.mp4` | under 3:00 | One drive through fog (overtaking, the convoy, the pothole, the all clear, breaking a car on purpose), then inside one car, the code, why QNX, running on QNX 8.0, results. **The Devpost video** (under 3 minutes). |
| `video/relay-2-building-on-relay.mp4` | 3:45 | For car makers: the API, negotiated manoeuvres, the decision layer and its neural network, private convoys, the codelabs. Linked from the description. |
| `video/relay-3-demos-and-setup.mp4` | set by the final narration | The build in a container, the eight QNX-enabled cars, a live run, then all eleven demos in 3D and from above. Linked from the description. |

## What a scene can be

`card`, `table`, `code` (a real excerpt of a source file, found by a line of its text, with
numbered notes), `term` (real terminal output; the captures are in `viz/video/captures/`),
`replay` (the 3D replay of one or two recorded runs, with the top-down view under it) and
`diagram` (`viz/video/diagrams.js`). Each scene has a `say`: the narration, which is also
the caption.

One colour code runs through all of them: blue for QNX and Relay names and the step being
explained, amber for a measurement or the output to look at, red for the bad outcome,
green for the good one, grey for context.

## Render

Needs Node, ffmpeg and Google Chrome on the host. The scenes replay the recordings in
`viz/sample/` (recorded on the QNX fleet with `./demo.sh`).

```bash
node tools/make_video.mjs 1
```

```bash
node tools/make_video.mjs 3 --stills /tmp/stills --at 0.6
```

The second form writes one picture per scene, for checking a change without a full render.
Render one video at a time: two at once stall each other.

## Narration

Each video's narration is one recording of its script (`viz/video/voice/vN-script.txt`,
one paragraph per scene). `tools/split_voice.mjs` finds the pauses in the recording and
matches them to the ends of the sentences, so the scenes change where the voice does:

```bash
node tools/split_voice.mjs 3 path/to/recording.mp3
```

It writes `viz/video/voice/v3.mp3` (not committed) and `v3.cuts.json`. With no recording,
`make_video.mjs` falls back to the macOS `say` voice, scene by scene.

## Preview in a browser

```bash
viz/serve.sh
```

Then open `http://127.0.0.1:8090/viz/video/film.html?v=1`. Space plays, the arrow keys step
through the scenes. The replay pages themselves are `viz/index.html` (top-down) and
`viz/3d.html` (keys C / D / O for the cameras, 1-8 to follow a car, F for fog), and
`viz/demos.html` lists the eleven demos.

The terminal output in the `term` scenes is saved from the running fleet in
`viz/video/captures/`. It is typeset by the video page, not a screen recording.

Video 1's "running on QNX 8.0" scene is a screen recording of the real fleet, made on
12 Dec 2026: `fleet.sh up 8` (booted in 11 s), the deploy, `uname -a` on car 1 (QNX 8.0.0,
QEMU_virt aarch64le) and `fleet/run.sh sim/scenarios/fog_breakdown.json` ending "cars
crashed: 0 of 8". It is cropped to the terminal and sped up to fit the 10 s of narration
(`viz/video/captures/fleet-run-2026-12-12.mp4`, played by the `footage` scene kind).
