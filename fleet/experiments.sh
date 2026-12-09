#!/usr/bin/env bash
# Run every experiment on the QNX fleet and write the results table (runs/results.md).
# Needs the fleet up:  ./fleet/fleet.sh up 8 && ./fleet/run.sh --deploy
#   fleet/experiments.sh [SEEDS]      SEEDS: how many random seeds per experiment (default 3)
#   ONLY='convoy-*' fleet/experiments.sh   rerun only the matching rows; the others' results are kept
set -uo pipefail
cd "$(dirname "$0")/.."
SEEDS="${1:-3}"
K="-k /tmp/relay/fleet.key"
BUSY="-b 400:500 -t 5"          # Maker A: CPU busy 400 ms of every 500 ms + map-tile flood
FOG=sim/scenarios/fog_pileup.json
HOP=sim/scenarios/fog_pileup_multihop.json
CLEAR=sim/scenarios/clear_road.json
OUT=runs/results.md
[ -n "${ONLY:-}" ] || : > runs/results.tsv
touch runs/results.tsv

run() {   # name scenario model env...
  local name=$1 sc=$2 model=$3; shift 3
  if [ -n "${ONLY:-}" ]; then
    local p hit=""                       # ONLY: patterns separated by |
    local pats; IFS='|' read -r -a pats <<< "$ONLY"
    for p in "${pats[@]}"; do case "$name" in ($p) hit=1 ;; esac; done
    [ -n "$hit" ] || return 0
    awk -F'\t' -v n="$name" '$1 != n' runs/results.tsv > runs/results.tsv.tmp && mv runs/results.tsv.tmp runs/results.tsv
  fi
  for s in $(seq 1 "$SEEDS"); do
    local label="exp-$name-s$s"
    env "$@" SEED=$s timeout 180 ./fleet/run.sh "$sc" "$label" "$model" >/dev/null 2>&1
    python3 tools/run_summary.py "runs/$label" "$name" >> runs/results.tsv
    echo "  $name seed $s: $(tail -1 runs/results.tsv | cut -f3-5)"
  done
}

echo "== fog pile-up: with and without Relay"
run no-relay           "$FOG" human
run relay              "$FOG" human+relay       RELAY_OPTS="$K"
run no-relay-multihop  "$HOP" human
run relay-multihop     "$HOP" human+relay       RELAY_OPTS="$K"
echo "== crash site on a two-way road: tailgater, hard shoulder, oncoming cars"
CRASH=sim/scenarios/crash_site.json
run crash-no-relay        "$CRASH" human
run crash-relay-no-escape "$CRASH" human+relay   RELAY_OPTS="$K" DRIVER_OPTS=-E
run crash-relay           "$CRASH" human+relay   RELAY_OPTS="$K"
echo "== busy car: Maker A's app hogging the CPU and flooding the radio on every car"
# escape to the shoulder off (-E), so the only difference between A, B and C is the QNX
# setting; then the same with escape on: swerving hides part of a late warning's effect
run A-qnx-as-designed  "$FOG" human+relay       RELAY_OPTS="$K"    MAKER_OPTS="$BUSY" DRIVER_OPTS=-E
run B-no-inheritance   "$FOG" human+relay       RELAY_OPTS="$K -I" MAKER_OPTS="$BUSY" DRIVER_OPTS=-E
run C-one-queue        "$FOG" human+relay       RELAY_OPTS="$K -n" MAKER_OPTS="$BUSY" DRIVER_OPTS=-E
run A-escape-on        "$FOG" human+relay       RELAY_OPTS="$K"    MAKER_OPTS="$BUSY"
run B-escape-on        "$FOG" human+relay       RELAY_OPTS="$K -I" MAKER_OPTS="$BUSY"
run C-escape-on        "$FOG" human+relay       RELAY_OPTS="$K -n" MAKER_OPTS="$BUSY"
echo "== relayd killed on car 3 at 3.5 s, just before the danger"
run restart            "$FOG" human+relay       RELAY_OPTS="$K" KILL_CAR=3 KILL_S=3.5
echo "== security: car 8 hacked, forging warnings on a clear road"
run attack-unsigned    "$CLEAR" human+relay     ATTACK_CAR=8 ATTACK_S=4
run attack-signed      "$CLEAR" human+relay     RELAY_OPTS="$K" ATTACK_CAR=8 ATTACK_S=4
echo "== security: a genuine warning recorded in a fog run, replayed 8 s into a clear-road run"
env RELAY_OPTS="$K" RECORD_CAR=8 SEED=1 timeout 180 ./fleet/run.sh "$FOG" exp-record human+relay >/dev/null 2>&1
run replay-unsigned    "$CLEAR" human+relay     REPLAY_CAR=8 REPLAY_S=8
run replay-signed      "$CLEAR" human+relay     RELAY_OPTS="$K" REPLAY_CAR=8 REPLAY_S=8

echo "== security: messages changed on the way (genuine signatures kept), by car 8"
run tamper-origin-tag-only "$FOG" human+relay   RELAY_OPTS="$K -O" TAMPER_CAR=8 TAMPER_S=2
run tamper-hop-tags        "$FOG" human+relay   RELAY_OPTS="$K"    TAMPER_CAR=8 TAMPER_S=2
echo "== security: lead car hacked WITH the key, lying about a stopped object on a clear road"
run lie-believed           "$CLEAR" human+relay RELAY_OPTS="$K" LIE_CAR=1 LIE_S=3 DRIVER_OPTS=-S
run lie-sense-check        "$CLEAR" human+relay RELAY_OPTS="$K" LIE_CAR=1 LIE_S=3
echo "== security, per-vehicle certificates (relayd -c): forgery with a guessed tag, with a self-made certificate,"
echo "   under another car's id, tampering, an insider's lie, and the same insider after revocation"
C="-c /tmp/relay/certs"
run cert-forge-guess       "$CLEAR" human+relay RELAY_OPTS="$C" ATTACK_CAR=8 ATTACK_S=4
run cert-forge-rogue       "$CLEAR" human+relay RELAY_OPTS="$C" ATTACK_CAR=8 ATTACK_S=4 ATTACK_OPTS="-c /tmp/relay/rogue"
run cert-forge-stolen-id   "$CLEAR" human+relay RELAY_OPTS="$C" ATTACK_CAR=8 ATTACK_S=4 ATTACK_OPTS="-c /tmp/relay/certs"
run cert-tamper            "$FOG"   human+relay RELAY_OPTS="$C" TAMPER_CAR=8 TAMPER_S=2
run cert-lie               "$CLEAR" human+relay RELAY_OPTS="$C" LIE_CAR=1 LIE_S=3
run cert-lie-revoked       "$CLEAR" human+relay RELAY_OPTS="$C" LIE_CAR=1 LIE_S=3 REVOKED=1001
echo "== radio jammed for the whole run (share of messages lost)"
run jam-50                 "$FOG" human+relay   RELAY_OPTS="$K" SIM_OPTS="--jam 0.5,0,15"
run jam-90                 "$FOG" human+relay   RELAY_OPTS="$K" SIM_OPTS="--jam 0.9,0,15"
run jam-100                "$FOG" human+relay   RELAY_OPTS="$K" SIM_OPTS="--jam 1.0,0,15"
echo "== merge: lane 0 blocked by a wreck, busy lane 1, an old car without Relay behind"
MERGE=sim/scenarios/merge.json
run merge-no-manoeuvres    "$MERGE" human+relay RELAY_OPTS="$K" DRIVER_OPTS=-M
run merge                  "$MERGE" human+relay RELAY_OPTS="$K"
run merge-fake-accept-naive "$MERGE" human+relay RELAY_OPTS="$K" FAKE_CAR=7 FAKE_S=0 DRIVER_OPTS=-N
run merge-fake-accept      "$MERGE" human+relay RELAY_OPTS="$K" FAKE_CAR=7 FAKE_S=0
echo "== overtaking in fog on a two-way road: car 2 passes slow car 1 through the oncoming lane"
OVT=sim/scenarios/overtake.json
run overtake-no-relay        "$OVT" human
run overtake-relay           "$OVT" human+relay RELAY_OPTS="$K"
run overtake-old-oncoming    sim/scenarios/overtake_old_oncoming.json human+relay RELAY_OPTS="$K"
run overtake-old-oncoming-rule sim/scenarios/overtake_old_oncoming.json human+relay RELAY_OPTS="$K" DRIVER_OPTS=-R
echo "== overtaking in fog with a queue: car 6 behind car 2 also wants to pass"
OVQ=sim/scenarios/overtake_queue.json
run overtake-queue-no-relay  "$OVQ" human
run overtake-queue-relay     "$OVQ" human+relay RELAY_OPTS="$K"
echo "== pothole under water in the eastbound lane: lidar can't see it, a wheel feels it"
PH=sim/scenarios/pothole.json
run pothole-no-relay         "$PH" human
run pothole-relay            "$PH" human+relay RELAY_OPTS="$K"
echo "== convoy: the lead truck asks FOLLOW ME, KEEP DISTANCE 40 m, then STOP; each car decides"
CV=sim/scenarios/convoy.json
run convoy-no-relay          "$CV" human
run convoy-relay             "$CV" human+relay RELAY_OPTS="$K"
run convoy-relay-advisor     "$CV" human+relay RELAY_OPTS="$K" DRIVER_OPTS=-A
echo "== private convoy group: 4 members and a stranger between them (see the cars' logs: grep '^convoy')"
run private-convoy           sim/scenarios/private_convoy.json human+relay RELAY_OPTS="$K"
echo "== risk advisor: does it help without Relay, and does a busy app delay it?"
run advisor-no-relay         "$FOG" human       DRIVER_OPTS=-A
run advisor-busy             "$CV" human+relay  RELAY_OPTS="$K" DRIVER_OPTS=-A MAKER_OPTS="$BUSY"
run advisor-busy-no-inheritance "$CV" human+relay RELAY_OPTS="$K" DRIVER_OPTS=-A MAKER_OPTS="$BUSY" ADVISOR_OPTS=-I
echo "== crash everything: on every car, 0.6 s before the danger, a car maker's app goes wrong"
echo "   (CPU hog, steering hijack, crash, memory grab, peeking, message flood) and relayd is killed, then crashes"
run chaos-all              "$FOG" human+relay   RELAY_OPTS="$K" CHAOS_CARS=all CHAOS_S=3.0

python3 tools/run_summary.py --table runs/results.tsv > "$OUT"
[ -n "${ONLY:-}" ] && { cat "$OUT"; exit 0; }      # a partial rerun: no conformance test
echo "== protocol conformance (two cars)"
./fleet/conformance.sh > runs/conformance.txt 2>&1; tail -1 runs/conformance.txt | tee -a "$OUT"
cat "$OUT"
