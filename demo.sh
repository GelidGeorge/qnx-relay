#!/usr/bin/env bash
# One command demo: 12 QNX 8.0 cars on one road in fog, without and then with Relay (and
# its example safety app, ChainBreak), then a replay page comparing the two.
#
#   ./demo.sh              the drive: overtaking, a convoy (FOLLOW ME, KEEP DISTANCE, STOP)
#                          with a private group, a pothole, a broken-down car, a lane change
#                          into busy traffic, a cow that walks off (the all clear), busy cars
#                          and every fault on one car, in one run (about 2 minutes)
#
# Each feature on its own:
#   ./demo.sh fog          fog pile-up, without vs with Relay
#   ./demo.sh breakdown    the stalled vehicle is a Relay car and warns by radio: 8 crashes vs none
#   ./demo.sh crash        crash site on a two-way road: tailgater, shoulder escape, oncoming cars
#   ./demo.sh merge        blocked lane: no manoeuvres vs the manoeuvre protocol (lane changes)
#   ./demo.sh overtake     overtaking in fog on a two-way road: lidar alone vs asking the oncoming lane
#   ./demo.sh pothole      a pothole under water: every car hits it vs Relay warning the cars behind
#   ./demo.sh busy         Maker A's app hogging every car: QNX as designed vs inheritance off
#   ./demo.sh chaos        crash everything on every car just before the danger (relay_chaos)
#
# Bundled recordings (viz/sample/, no QNX needed):
#   ./demo.sh replay       the drive (viz/demos.html lists it and each feature on its own)
#   ./demo.sh replay-NAME  one of: fog breakdown crash merge overtake queue pothole convoy busy
#                          everything private chaos (chaos: an app at priority 63 on stock QNX
#                          vs everything crashed, locked down)
#
# Needs the one-time setup in README.md (SDP, image, patched QEMU). Without Apple Silicon:
#   FLEET_ACCEL=tcg CARS=4 ./demo.sh   (slower, fewer cars; scenarios use 8 cars by default)
set -euo pipefail
cd "$(dirname "$0")"
WHAT="${1:-journey}"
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

S=viz/sample
case "$WHAT" in
  replay)           echo "All demos: http://127.0.0.1:$PORT/viz/demos.html"
                    serve $S/journey-without.jsonl $S/journey-with.jsonl "Without Relay" "With Relay" ;;
  replay-fog)       serve $S/fog-without.jsonl $S/fog-with.jsonl ;;
  replay-breakdown) serve $S/breakdown-without.jsonl $S/breakdown-with.jsonl \
                          "Broken-down vehicle, without Relay" "It warns through Relay" ;;
  replay-crash)     serve $S/crash-site-without.jsonl $S/crash-site-with.jsonl \
                          "Crash site, without Relay" "Crash site, with Relay" ;;
  replay-merge)     serve $S/merge-without.jsonl $S/merge-with.jsonl \
                          "Blocked lane, no manoeuvres" "Blocked lane, manoeuvre protocol" ;;
  replay-overtake)  serve $S/overtake-without.jsonl $S/overtake-with.jsonl \
                          "Overtaking in fog, lidar alone" "Overtaking in fog, asking the oncoming lane through Relay" ;;
  replay-queue)     serve $S/queue-without.jsonl $S/queue-with.jsonl \
                          "Queue overtaking, no Relay" "Queue overtaking, with Relay" ;;
  replay-pothole)   serve $S/pothole-without.jsonl $S/pothole-with.jsonl \
                          "Pothole under water, no Relay" "Pothole under water, with Relay" ;;
  replay-convoy)    serve $S/convoy-without.jsonl $S/convoy-with.jsonl \
                          "Convoy in fog, no Relay" "Convoy in fog, requests and answers through Relay" ;;
  replay-busy)      serve $S/busy-no-inheritance.jsonl $S/busy-qnx.jsonl \
                          "Busy car, priority inheritance OFF" "Busy car, QNX as designed" ;;
  replay-everything) serve $S/everything-calm.jsonl $S/everything-crashed.jsonl \
                          "Nothing wrong" "Crash everything on every car" ;;
  replay-private)   serve $S/private-convoy.jsonl $S/private-convoy.jsonl \
                          "Private convoy group" "Private convoy group (same run)" ;;
  replay-chaos)     serve $S/chaos-stock-qnx.jsonl $S/chaos-locked-down.jsonl \
                          "Car maker's app at priority 63 (QNX defaults)" "Crash everything (procnto -P 21, rate limits, devices locked)" ;;
  replay-*)         sed -n '/^# Bundled/,/^#$/p' "$0"; exit 1 ;;
esac

case "$WHAT" in
  journey|fog|breakdown|crash|merge|overtake|pothole|chaos|busy) ;;
  *) sed -n '2,/^set -euo/p' "$0" | sed '$d'; exit 1 ;;
esac

N="$(./fleet/fleet.sh list | wc -l | tr -d ' ')"
NEED=8; [ "$WHAT" = journey ] && NEED=12
if [ "$N" -lt "$NEED" ]; then
  ./fleet/fleet.sh down >/dev/null 2>&1 || true
  ./fleet/fleet.sh up "$NEED"
fi
./fleet/run.sh --deploy
K="-k /tmp/relay/fleet.key"
SC=sim/scenarios/fog_pileup_multihop.json
STAMP="$(date +%H%M%S)"

case "$WHAT" in
  journey)
    JS=sim/scenarios/journey.json
    echo "== 1/2 the drive without Relay: each car has only its own eyes and lidar in fog"
    ./fleet/run.sh "$JS" "demo-$STAMP-journey-without" human | grep -E 'cars crashed|pothole hits|control replies'
    echo "== 2/2 the same drive with Relay; at 9 s every fault is injected on car 6"
    RELAY_OPTS="$K" CHAOS_CARS=6 CHAOS_S=9.0 ./fleet/run.sh "$JS" "demo-$STAMP-journey-with" human+relay | grep -E 'cars crashed|pothole hits|control replies'
    serve "runs/demo-$STAMP-journey-without/world.jsonl" "runs/demo-$STAMP-journey-with/world.jsonl" \
          "Without Relay" "With Relay"
    ;;
  fog)
    echo "== 1/2 without Relay: drivers rely on their own eyes and lidar in fog"
    ./fleet/run.sh "$SC" "demo-$STAMP-without" human | sed -n '/cars crashed/,/control replies/p'
    echo "== 2/2 with Relay"
    RELAY_OPTS="$K" ./fleet/run.sh "$SC" "demo-$STAMP-with" human+relay | sed -n '/cars crashed/,/control replies/p'
    serve "runs/demo-$STAMP-without/world.jsonl" "runs/demo-$STAMP-with/world.jsonl"
    ;;
  breakdown)
    BD=sim/scenarios/fog_breakdown.json
    echo "== 1/2 a broken-down vehicle in the lane, in fog, without Relay"
    ./fleet/run.sh "$BD" "demo-$STAMP-bd-without" human | sed -n '/cars crashed/,/control replies/p'
    echo "== 2/2 the same vehicle runs Relay and says it has broken down; each car behind decides what to do"
    RELAY_OPTS="$K" ./fleet/run.sh "$BD" "demo-$STAMP-bd-with" human+relay | sed -n '/cars crashed/,/control replies/p'
    serve "runs/demo-$STAMP-bd-without/world.jsonl" "runs/demo-$STAMP-bd-with/world.jsonl" \
          "Broken-down vehicle, without Relay" "It warns through Relay"
    ;;
  crash)
    CS=sim/scenarios/crash_site.json
    echo "== 1/2 crash site without Relay"
    ./fleet/run.sh "$CS" "demo-$STAMP-crash-without" human | sed -n '/cars crashed/,/control replies/p'
    echo "== 2/2 crash site with Relay"
    RELAY_OPTS="$K" ./fleet/run.sh "$CS" "demo-$STAMP-crash-with" human+relay | sed -n '/cars crashed/,/car-side/p'
    serve "runs/demo-$STAMP-crash-without/world.jsonl" "runs/demo-$STAMP-crash-with/world.jsonl" \
          "Crash site, without Relay" "Crash site, with Relay"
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
esac
