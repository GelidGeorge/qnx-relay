#!/usr/bin/env bash
# Training runs for the risk advisor (tools/train_advisor.py): the fog pile-up and the crash
# site driven at 30-80 km/h in thick fog (lidar 35 m) and lighter fog (60 m), without Relay,
# so the model sees how the risk changes with speed and visibility. Writes runs/train-*.
# Needs the fleet up and the car software deployed. About 25 minutes.
set -uo pipefail
cd "$(dirname "$0")/.."
mkdir -p runs/train-scenarios
for base in fog_pileup crash_site; do
  for kmh in 30 40 50 60 70 80; do
    for range in 35 60; do
      sc=runs/train-scenarios/$base-$kmh-$range.json
      python3 - "$base" "$kmh" "$range" "$sc" <<'PY'
import json, sys
base, kmh, rng, out = sys.argv[1], float(sys.argv[2]), float(sys.argv[3]), sys.argv[4]
s = json.load(open(f"sim/scenarios/{base}.json"))
v = kmh / 3.6
for c in s["cars"]:
    if c.get("v", 0) > 0 and not c.get("westbound"):
        c["v"] = v
s.setdefault("fog", {})["lidar_range_m"] = rng
s["duration_s"] = max(s.get("duration_s", 15), int(150 / v) + 6)   # long enough to reach the hazard
s["name"] = f"{base}-{int(kmh)}-{int(rng)}"
json.dump(s, open(out, "w"), indent=1)
PY
      label=train-$base-$kmh-$range
      SEED=11 timeout 240 ./fleet/run.sh "$sc" "$label" human >/dev/null 2>&1
      echo "$label: $(python3 tools/run_summary.py runs/$label $label | cut -f3)"
    done
  done
done
