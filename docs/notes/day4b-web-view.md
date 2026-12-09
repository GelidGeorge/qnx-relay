# Web view (replay)

`viz/index.html` is a single self-contained page (no libraries, no internet) that replays
recorded runs top-down, two runs stacked and synced in time: without Relay above, with
Relay below.

- Cars as seen from above, speed in km/h, brake lights, hazard lights, crashes.
- Fog: shaded; the clear circle around each car is what its lidar can see (35 m).
- Relay safety messages as red ripples from the car that transmitted them (the first
  warning bold, later ones faint); beacons optional. The page decodes the Relay envelope
  from the first bytes of each transmission, as an over-the-air sniffer would. The cars
  never get this view.
- "What happened" log per run: who saw the danger, each relay hop, who braked, who
  crashed and how hard, who stopped safely.
- Controls: play/pause (space), scrub, 0.25x to 2x, step with arrow keys.

Run it:

    viz/serve.sh demo-multihop-human demo-multihop-human+relay     # prints the URL
    # or without any run of your own, the bundled sample:
    viz/serve.sh   then open  /viz/index.html?a=sample/without-relay.jsonl&b=sample/with-relay.jsonl

Opening the file directly also works: drop two `world.jsonl` files onto the page.
