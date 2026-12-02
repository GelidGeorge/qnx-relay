#!/usr/bin/env bash
# Run one scenario on the QNX fleet: world simulator on this machine, car software on
# each QNX car. Start the fleet first (fleet/fleet.sh up N) with N >= cars in the scenario.
#   fleet/run.sh SCENARIO.json LABEL [MODEL]       MODEL: human | aeb  (default human)
#   fleet/run.sh --deploy                          build the car software and copy it to every car
# Results: runs/LABEL/ (world.jsonl, summary.json, car<i>.log)
set -euo pipefail
cd "$(dirname "$0")/.."
FLEET=fleet/fleet.sh

deploy() {
  ./env/qnx-env.sh run 'source ~/qnx800/qnxsdp-env.sh >/dev/null && make -s -C ~/qnxprojects/relay/car'
  for i in $($FLEET list); do
    $FLEET ssh "$i" 'mkdir -p /tmp/relay'
    for f in car/build/aarch64le/* car/run_car.sh; do $FLEET cp "$i" "$f" /tmp/relay/; done
    $FLEET ssh "$i" 'chmod +x /tmp/relay/*'
  done &
  wait
  echo "deployed to cars: $($FLEET list | xargs)"
}

if [ "${1:-}" = --deploy ]; then deploy; exit 0; fi
SC="$1"; LABEL="$2"; MODEL="${3:-human}"
# cars lose /tmp when they restart: deploy if the car software is missing
$FLEET ssh 1 'test -x /tmp/relay/run_car.sh' 2>/dev/null || deploy
N=$(python3 -c "import json; print(len(json.load(open('$SC'))['cars']))")
OUT="runs/$LABEL"; mkdir -p "$OUT"
python3 sim/world.py "$SC" --out "$OUT" > "$OUT/sim.log" 2>&1 &
SIM=$!
sleep 0.5
for i in $(seq 1 "$N"); do
  $FLEET ssh "$i" "RELAY_OPTS='${RELAY_OPTS:-}' /tmp/relay/run_car.sh $i $MODEL" > "$OUT/car$i.log" 2>&1 &
done
wait $SIM
wait
sed -n '/done in/,$p' "$OUT/sim.log"
echo "car-side summaries:"
for i in $(seq 1 "$N"); do grep -h 'driver\|carlink .*run over' "$OUT/car$i.log" | sed "s/^/  [car $i] /"; done
