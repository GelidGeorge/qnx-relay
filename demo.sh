#!/usr/bin/env bash
# One command demo: 8 QNX 8.0 cars in fog, without and then with Relay + ChainBreak,
# then a replay page comparing the two.
#
#   ./demo.sh              fog pile-up, without vs with Relay (about 3 minutes)
#   ./demo.sh busy         Maker A's app hogging every car: QNX as designed vs inheritance off
#   ./demo.sh replay       just serve the bundled recordings (no QNX needed)
#   ./demo.sh replay-busy  bundled busy-car recordings: inheritance off vs QNX as designed
#   ./demo.sh crash        crash site on a two-way road: tailgater, shoulder escape, oncoming cars
#   ./demo.sh replay-crash bundled crash-site recordings
#   ./demo.sh merge        blocked lane: no manoeuvres vs the manoeuvre protocol (lane changes)
#   ./demo.sh replay-merge bundled merge recordings
#   ./demo.sh overtake     overtaking in fog on a two-way road: lidar alone vs asking the oncoming lane
#   ./demo.sh replay-overtake bundled overtaking recordings
#   ./demo.sh pothole      a pothole under water: every car hits it vs Relay warning the cars behind
#   ./demo.sh replay-pothole bundled pothole recordings
#   ./demo.sh chaos        crash everything on every car just before the danger (relay_chaos)
#   ./demo.sh replay-chaos bundled: an app at priority 63 on stock QNX vs everything crashed, locked down
#
# Needs the one-time setup in README.md (SDP, image, patched QEMU). Without Apple Silicon:
#   FLEET_ACCEL=tcg CARS=4 ./demo.sh   (slower, fewer cars; scenarios use 8 cars by default)
set -euo pipefail
cd "$(dirname "$0")"
WHAT="${1:-fog}"
PORT="${PORT:-8090}"

serve() {   # $1 $2: world.jsonl paths relative to the repo; $3 $4: optional labels
  local extra=""
  [ -n "${3:-}" ] && extra="&la=$(python3 -c 'import sys,urllib.parse;print(urllib.parse.quote(sys.argv[1]))' "$3")&lb=$(python3 -c 'import sys,urllib.parse;print(urllib.parse.quote(sys.argv[1]))' "$4")"
  echo
  echo "Replay: http://127.0.0.1:$PORT/viz/index.html?a=../$1&b=../$2$extra"
  echo "In 3D:  http://127.0.0.1:$PORT/viz/3d.html?a=../$1&b=../$2$extra"
  echo "(Ctrl-C to stop the web server)"
  exec python3 -m http.server "$PORT" --bind 127.0.0.1
}

if [ "$WHAT" = replay ]; then
  serve viz/sample/without-relay.jsonl viz/sample/with-relay.jsonl
fi
if [ "$WHAT" = replay-busy ]; then
  serve viz/sample/busy-no-inheritance.jsonl viz/sample/busy-qnx.jsonl \
        "Busy car, priority inheritance OFF" "Busy car, QNX as designed"
fi

if [ "$WHAT" = replay-crash ]; then
  serve viz/sample/crash-site-without-relay.jsonl viz/sample/crash-site-with-relay.jsonl \
        "Crash site, without Relay" "Crash site, with Relay + ChainBreak"
fi

if [ "$WHAT" = replay-chaos ]; then
  serve viz/sample/chaos-stock-qnx.jsonl viz/sample/chaos-locked-down.jsonl \
        "Car maker's app at priority 63 (QNX defaults)" "Crash everything (procnto -P 21, rate limits, devices locked)"
fi
if [ "$WHAT" = replay-merge ]; then
  serve viz/sample/merge-without-manoeuvres.jsonl viz/sample/merge-with-manoeuvres.jsonl \
        "Blocked lane, no manoeuvres" "Blocked lane, manoeuvre protocol"
fi

if [ "$WHAT" = replay-overtake ]; then
  serve viz/sample/overtake-without-relay.jsonl viz/sample/overtake-with-relay.jsonl \
        "Overtaking in fog, lidar alone" "Overtaking in fog, asking the oncoming lane through Relay"
fi

if [ "$WHAT" = replay-pothole ]; then
  serve viz/sample/pothole-without-relay.jsonl viz/sample/pothole-with-relay.jsonl \
        "Pothole under water, no Relay" "Pothole under water, with Relay"
fi

N="$(./fleet/fleet.sh list | wc -l | tr -d ' ')"
if [ "$N" -lt 8 ]; then
  ./fleet/fleet.sh down >/dev/null 2>&1 || true
  ./fleet/fleet.sh up 8
fi
./fleet/run.sh --deploy
K="-k /tmp/relay/fleet.key"
SC=sim/scenarios/fog_pileup_multihop.json
STAMP="$(date +%H%M%S)"

case "$WHAT" in
  fog)
    echo "== 1/2 without Relay: drivers rely on their own eyes and lidar in fog"
    ./fleet/run.sh "$SC" "demo-$STAMP-without" human | sed -n '/cars crashed/,/control replies/p'
    echo "== 2/2 with Relay + ChainBreak"
    RELAY_OPTS="$K" ./fleet/run.sh "$SC" "demo-$STAMP-with" human+relay | sed -n '/cars crashed/,/control replies/p'
    serve "runs/demo-$STAMP-without/world.jsonl" "runs/demo-$STAMP-with/world.jsonl"
    ;;
  crash)
    CS=sim/scenarios/crash_site.json
    echo "== 1/2 crash site without Relay"
    ./fleet/run.sh "$CS" "demo-$STAMP-crash-without" human | sed -n '/cars crashed/,/control replies/p'
    echo "== 2/2 crash site with Relay + ChainBreak"
    RELAY_OPTS="$K" ./fleet/run.sh "$CS" "demo-$STAMP-crash-with" human+relay | sed -n '/cars crashed/,/car-side/p'
    serve "runs/demo-$STAMP-crash-without/world.jsonl" "runs/demo-$STAMP-crash-with/world.jsonl" \
          "Crash site, without Relay" "Crash site, with Relay + ChainBreak"
    ;;
  merge)
    MS=sim/scenarios/merge.json
    echo "== 1/2 lane 0 blocked ahead, lane 1 busy, old car without Relay behind: no manoeuvres"
    RELAY_OPTS="$K" DRIVER_OPTS=-M ./fleet/run.sh "$MS" "demo-$STAMP-merge-without" human+relay | sed -n '/cars crashed/,/control replies/p'
    echo "== 2/2 same with the manoeuvre protocol"
    RELAY_OPTS="$K" ./fleet/run.sh "$MS" "demo-$STAMP-merge-with" human+relay | grep -E 'cars crashed|manoeuvre'
    serve "runs/demo-$STAMP-merge-without/world.jsonl" "runs/demo-$STAMP-merge-with/world.jsonl" \
          "Blocked lane, no manoeuvres" "Blocked lane, manoeuvre protocol"
    ;;
  overtake)
    OS=sim/scenarios/overtake.json
    echo "== 1/2 car 2 overtakes slow car 1 in fog when its own lidar sees the oncoming lane clear"
    ./fleet/run.sh "$OS" "demo-$STAMP-overtake-without" human | grep -E 'cars crashed|hit|overtaking'
    echo "== 2/2 same, but it asks the oncoming lane through Relay first"
    RELAY_OPTS="$K" ./fleet/run.sh "$OS" "demo-$STAMP-overtake-with" human+relay | grep -E 'cars crashed|overtaking'
    serve "runs/demo-$STAMP-overtake-without/world.jsonl" "runs/demo-$STAMP-overtake-with/world.jsonl" \
          "Overtaking in fog, lidar alone" "Overtaking in fog, asking the oncoming lane through Relay"
    ;;
  pothole)
    PS=sim/scenarios/pothole.json
    echo "== 1/2 a pothole under water: nobody sees it coming"
    ./fleet/run.sh "$PS" "demo-$STAMP-pothole-without" human | grep -E 'pothole hits'
    echo "== 2/2 same, the first car's wheel feels it and warns the cars behind through Relay"
    RELAY_OPTS="$K" ./fleet/run.sh "$PS" "demo-$STAMP-pothole-with" human+relay | grep -E 'pothole hits'
    serve "runs/demo-$STAMP-pothole-without/world.jsonl" "runs/demo-$STAMP-pothole-with/world.jsonl" \
          "Pothole under water, no Relay" "Pothole under water, with Relay"
    ;;
  chaos)
    FOG=sim/scenarios/fog_pileup.json
    echo "== 1/2 fog pile-up with Relay, nothing wrong"
    RELAY_OPTS="$K" ./fleet/run.sh "$FOG" "demo-$STAMP-calm" human+relay | grep -E 'cars crashed'
    echo "== 2/2 the same, and on every car 0.6 s before the danger: a car maker's app goes wrong six ways,"
    echo "       relayd is killed and then crashes"
    RELAY_OPTS="$K" CHAOS_CARS=all CHAOS_S=3.0 ./fleet/run.sh "$FOG" "demo-$STAMP-chaos" human+relay | grep -E 'cars crashed|\[car 1\].*(chaos|driver)'
    serve "runs/demo-$STAMP-calm/world.jsonl" "runs/demo-$STAMP-chaos/world.jsonl" \
          "Nothing wrong" "Crash everything on every car"
    ;;
  busy)
    BUSY="-b 400:500 -t 5"
    echo "== 1/2 Maker A's app busy 400 ms of every 500 ms on every car; QNX as designed (car 1 traced)"
    TRACE_CAR=1 RELAY_OPTS="$K" MAKER_OPTS="$BUSY" ./fleet/run.sh sim/scenarios/fog_pileup.json "demo-$STAMP-busy-qnx" human+relay | grep -E 'cars crashed|kernel trace'
    python3 tools/trace_report.py "runs/demo-$STAMP-busy-qnx/car1.trace.txt"
    echo "== 2/2 same, with priority inheritance switched off on /dev/relay (car 1 traced)"
    TRACE_CAR=1 RELAY_OPTS="$K -I" MAKER_OPTS="$BUSY" ./fleet/run.sh sim/scenarios/fog_pileup.json "demo-$STAMP-busy-noinherit" human+relay | grep -E 'cars crashed|kernel trace'
    python3 tools/trace_report.py "runs/demo-$STAMP-busy-noinherit/car1.trace.txt"
    serve "runs/demo-$STAMP-busy-noinherit/world.jsonl" "runs/demo-$STAMP-busy-qnx/world.jsonl" \
          "Busy car, priority inheritance OFF" "Busy car, QNX as designed"
    ;;
  *) sed -n '2,14p' "$0"; exit 1 ;;
esac
