#!/usr/bin/env bash
# Protocol conformance test on two QNX-enabled cars (car 1: tester on the raw radio, car 2: relayd
# under test). Checks relayd against docs/relay-protocol.md. Needs the fleet up (2+ cars).
#   fleet/conformance.sh [-v]       results: runs/conformance/car1.log; exit 0 = all passed
set -euo pipefail
cd "$(dirname "$0")/.."
CONF_OPTS="${1:-}" RELAY_OPTS="-k /tmp/relay/fleet.key" ./fleet/run.sh sim/scenarios/lab.json conformance >/dev/null
sed -n '/conformance: tester/,$p' runs/conformance/car1.log | grep -v "^conformance exit"
grep -h "device under test done" runs/conformance/car2.log || true
grep -q "conformance: [0-9]* passed, 0 failed" runs/conformance/car1.log
