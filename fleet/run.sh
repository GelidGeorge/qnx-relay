#!/usr/bin/env bash
# Run one scenario on the QNX fleet: world simulator on this machine, car software on
# each QNX-enabled car. Start the fleet first (fleet/fleet.sh up N) with N >= cars in the scenario.
#   fleet/run.sh SCENARIO.json LABEL [MODEL]       MODEL: human | aeb  (default human)
#   fleet/run.sh --deploy                          build the car software and copy it to every car
#   APP_CAR=N APP='./ask keep 40' ...  also run your own app on car N (Relay codelab);
#                                      a scenario car's "app" does the same for that car
#   a scenario car's "maker_opts" runs Maker A's busy app on that car only (MAKER_OPTS: every car)
# Results: runs/LABEL/ (world.jsonl, summary.json, car<i>.log)
set -euo pipefail
cd "$(dirname "$0")/.."
FLEET=fleet/fleet.sh

deploy() {
  ./env/qnx-env.sh run 'source ~/qnx800/qnxsdp-env.sh >/dev/null && make -B -s -C ~/qnxprojects/relay/car'
  # shared fleet key (relayd -k), and per-vehicle keys and certificates (relayd -c): a demo
  # authority on this machine issues one certificate per car (fleet/make-certs.py)
  mkdir -p runs; [ -s runs/fleet.key ] || head -c 32 /dev/urandom > runs/fleet.key
  [ -s runs/certs/ca.key ] || python3 fleet/make-certs.py runs/certs 16 >/dev/null
  for i in $($FLEET list); do
    $FLEET ssh "$i" 'for p in run_car.sh relay_bench relay_conformance relay_chaos relay_spoof convoy maker_a driver advisor relay_guard relayd radio_net carlink; do slay -f "$p" >/dev/null 2>&1; done; sleep 1; mkdir -p /tmp/relay /tmp/relay/certs /tmp/relay/rogue'
    for f in car/build/aarch64le/carlink car/build/aarch64le/radio_net car/build/aarch64le/relayd car/build/aarch64le/relay_guard car/build/aarch64le/advisor car/build/aarch64le/driver \
             car/build/aarch64le/maker_a car/build/aarch64le/convoy car/build/aarch64le/relay_selftest car/build/aarch64le/relay_spoof car/build/aarch64le/relay_chaos car/build/aarch64le/relay_conformance car/build/aarch64le/relay_bench car/run_car.sh; do $FLEET cp "$i" "$f" /tmp/relay/; done
    $FLEET cp "$i" runs/fleet.key /tmp/relay/fleet.key
    for f in ca.pub car.key car.cert; do $FLEET cp "$i" runs/certs/car$i/$f /tmp/relay/certs/$f; $FLEET cp "$i" runs/certs/rogue/$f /tmp/relay/rogue/$f; done
    $FLEET ssh "$i" 'chmod +x /tmp/relay/*; chmod 600 /tmp/relay/certs/car.key'
  done
  # every car must now hold the build just made: a copy that failed must not pass silently
  want=$(cksum < car/build/aarch64le/relayd)
  for i in $($FLEET list); do
    [ "$($FLEET ssh "$i" 'cksum < /tmp/relay/relayd')" = "$want" ] || { echo "deploy FAILED on car $i: relayd there is not this build" >&2; exit 1; }
  done
  echo "deployed to cars: $($FLEET list | xargs)"
}

if [ "${1:-}" = --deploy ]; then deploy; exit 0; fi
SC="$1"; LABEL="$2"; MODEL="${3:-human}"
# cars lose /tmp when they restart: deploy if the car software is missing
$FLEET ssh 1 'test -x /tmp/relay/run_car.sh' 2>/dev/null || deploy
N=$(python3 -c "import json; print(len(json.load(open('$SC'))['cars']))")
OUT="runs/$LABEL"; mkdir -p "$OUT"
python3 sim/world.py "$SC" --out "$OUT" --seed "${SEED:-1}" ${SIM_OPTS:-} > "$OUT/sim.log" 2>&1 &
SIM=$!
sleep 0.5
chaos_s() {   # this car's "crash everything" start time, if it is one of CHAOS_CARS ("all" = every car)
  case " ${CHAOS_CARS:-} " in (*" $1 "*|" all ") echo "${CHAOS_S:-3.5}";; esac
}
for i in $(seq 1 "$N"); do
  $FLEET ssh "$i" "RADIO='$( [ -f runs/fleet/radio-net ] && echo net )' RELAY_OPTS='${RELAY_OPTS:-}' DRIVER_OPTS='${DRIVER_OPTS:-} $(python3 -c "import json; print(json.load(open('$SC'))['cars'][$i-1].get('driver_opts',''))")' MAKER_OPTS='${MAKER_OPTS:-$(python3 -c "import json; print(json.load(open('$SC'))['cars'][$i-1].get('maker_opts',''))")}' ADVISOR_OPTS='${ADVISOR_OPTS:-}' TRACE_SECS='$( [ "$i" = "${TRACE_CAR:-0}" ] && echo "${TRACE_SECS:-8}" )' ATTACK_S='$( [ "$i" = "${ATTACK_CAR:-0}" ] && echo "${ATTACK_S:-3}" )' ATTACK_OPTS='${ATTACK_OPTS:-}' REVOKED='${REVOKED:-}' RECORD='$( [ "$i" = "${RECORD_CAR:-0}" ] && echo 1 )' REPLAY_S='$( [ "$i" = "${REPLAY_CAR:-0}" ] && echo "${REPLAY_S:-8}" )' TAMPER_S='$( [ "$i" = "${TAMPER_CAR:-0}" ] && echo "${TAMPER_S:-3}" )' LIE_S='$( [ "$i" = "${LIE_CAR:-0}" ] && echo "${LIE_S:-3}" )' FAKE_S='$( [ "$i" = "${FAKE_CAR:-0}" ] && echo "${FAKE_S:-0}" )' CAR_MODEL='$(python3 -c "import json; print(json.load(open('$SC'))['cars'][$i-1].get('model',''))")' KILL_RELAYD_S='$( [ "$i" = "${KILL_CAR:-0}" ] && echo "${KILL_S:-3}" )' CHAOS_S='$(chaos_s "$i")' CHAOS_OPTS='${CHAOS_OPTS:-}' CONF_OPTS='${CONF_OPTS:-}' APP='$( if [ "$i" = "${APP_CAR:-0}" ]; then echo "${APP:-}"; else python3 -c "import json; print(json.load(open('$SC'))['cars'][$i-1].get('app',''))"; fi )' /tmp/relay/run_car.sh $i $MODEL" > "$OUT/car$i.log" 2>&1 &
done
wait $SIM
wait
sed -n '/done in/,$p' "$OUT/sim.log"
if [ -n "${TRACE_CAR:-}" ]; then          # fetch and decode the kernel trace of that car
  sleep 1
  scp -q -P $((2300 + TRACE_CAR)) -i "$(cd .. && pwd)/vm/ssh/id_ed25519" -o StrictHostKeyChecking=no \
      -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR "root@localhost:/dev/shmem/relay.kev" "$OUT/car$TRACE_CAR.kev"
  ./env/qnx-env.sh run "source ~/qnx800/qnxsdp-env.sh >/dev/null && traceprinter -f ~/qnxprojects/relay/$OUT/car$TRACE_CAR.kev > ~/qnxprojects/relay/$OUT/car$TRACE_CAR.trace.txt"
  echo "kernel trace: $OUT/car$TRACE_CAR.kev ($(wc -l < "$OUT/car$TRACE_CAR.trace.txt") lines decoded)"
fi
echo "car-side summaries:"
for i in $(seq 1 "$N"); do grep -h 'driver\|carlink .*run over\|maker_a: road\|chaos:' "$OUT/car$i.log" | sed "s/^/  [car $i] /"; done
