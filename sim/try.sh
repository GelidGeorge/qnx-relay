#!/usr/bin/env bash
# Quick host-only run: world simulator + Mac stub cars (no QNX). For tuning scenarios.
#   sim/try.sh SCENARIO LABEL [stub_car.py options...]
set -euo pipefail
cd "$(dirname "$0")/.."
SC="$1"; LABEL="$2"; shift 2
N=$(python3 -c "import json,sys; print(len(json.load(open('$SC'))['cars']))")
mkdir -p runs
python3 sim/world.py "$SC" --out "runs/$LABEL" > "runs/$LABEL.log" 2>&1 &
SIM=$!
sleep 0.5
python3 sim/stub_car.py "1-$N" "$@"
wait $SIM
sed -n '/done in/,$p' "runs/$LABEL.log"
