#!/bin/sh
# Measure Relay itself, as a messaging platform, on the QNX fleet (12 cars up).
#   ./fleet/bench.sh [NAME...]        default: every case below
# Each case runs sim/scenarios/bench_line.json with car 1 pinging and every other car
# answering (car/src/relay_bench.c), messages signed (relayd -k). Output: runs/bench-NAME/,
# then tools/bench_report.py writes runs/bench.md.
set -eu
cd "$(dirname "$0")/.."
PINGS=${PINGS:-120}

# NAME  URGENCY  LOSS  MAKER_OPTS (every car's maker app: - none, or a load)  BENCH PRIORITY (- = default 10)
# The load spins 400 ms of every 500 ms at priority 20 and floods BULK messages: the "busy" cases
# keep the bench app below it (10), the "...hi" cases run it above it (30), as a maker would run
# an app that must not wait.
CASES='normal      normal 0    -                 -
safety      safety 0    -                 -
loss10      normal 0.10 -                 -
loss30      normal 0.30 -                 -
loss50      normal 0.50 -                 -
safety30    safety 0.30 -                 -
busy        normal 0    -b_400:500_-t_20  -
busysafety  safety 0    -b_400:500_-t_20  -
busyhi      normal 0    -b_400:500_-t_20  30
busysafetyhi safety 0   -b_400:500_-t_20  30'

want="${*:-}"
echo "$CASES" | while read -r name urg loss load prio; do
  if [ -n "$want" ]; then case " $want " in *" $name "*) ;; *) continue ;; esac; fi
  # the apps: car 1 pings, the others answer. SAFETY needs the relay/safety ability (root);
  # NORMAL runs as an ordinary user, like a car maker's app.
  as=$([ "$prio" != - ] && echo "on -p $prio " || true)$([ "$urg" = safety ] && echo "" || echo "on -u qnxuser ")
  sc="runs/bench-$name.json"
  python3 - "$sc" "$urg" "$PINGS" "$as" <<'EOF'
import json, sys
out, urg, pings, as_ = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4]
sc = json.load(open("sim/scenarios/bench_line.json"))
for c in sc["cars"]:
    mode = f"-p -n {pings} -t 200 -s 3" if c["id"] == 1 else "-e"
    c["app"] = f"{as_}./relay_bench -i {c['id']} {mode} -u {urg} -H 8"
json.dump(sc, open(out, "w"), indent=1)
EOF
  sim=""; [ "$loss" != 0 ] && sim="--jam $loss,0,999"
  mk=""; [ "$load" != - ] && mk=$(echo "$load" | tr _ ' ')
  echo "== bench $name: $urg, radio loss $loss, load: ${mk:-none}"
  RELAY_OPTS="-k /tmp/relay/fleet.key" SIM_OPTS="$sim" MAKER_OPTS="$mk" SEED=1 \
    ./fleet/run.sh "$sc" "bench-$name" human+relay < /dev/null > /dev/null 2>&1 || true
  grep -h "relay_bench: all answers\|relay_bench: car 1 sent" "runs/bench-$name/car1.log" || echo "   (no summary: see runs/bench-$name/car1.log)"
done
python3 tools/bench_report.py
