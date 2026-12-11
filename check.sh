#!/usr/bin/env bash
# One command to check Relay's claims.
#
#   ./check.sh          any computer with Python 3, no QNX needed (a few seconds):
#                       recounts the crashes in every bundled recording (viz/sample/,
#                       recorded on QNX 8.0 cars) and checks them against the README
#   ./check.sh qnx      also, on running QNX cars (./fleet/fleet.sh up 2 first):
#                       builds the car software with the QNX SDP, copies it to every car, confirms car 1 runs
#                       QNX 8, and runs the 35-check protocol conformance test on cars 1 and 2
#
# Prints one PASS or FAIL line per check; exits 0 only if every check passed.
set -uo pipefail
cd "$(dirname "$0")"
FAILS=0

echo "== Recordings (viz/sample/): crashed cars, without Relay vs with Relay"
python3 - <<'EOF' || FAILS=$((FAILS + 1))
import json, sys
# recording pair -> (crashed without, crashed with), as stated in README.md
CLAIMS = [
    ("journey",    "the drive, 12 cars",                 10, 0),
    ("fog",        "fog pile-up, 8 cars",                 8, 1),
    ("breakdown",  "broken-down vehicle warns, 8 cars",   8, 0),
    ("crash-site", "crash site on a two-way road",        8, 1),
    ("overtake",   "overtaking in fog",                   4, 0),
    ("convoy",     "convoy behind a slow truck",          6, 0),
    ("queue",      "queue in fog",                        5, 0),
]
# same scenario, QNX as designed vs a protection removed
PAIRS = [
    ("busy-no-inheritance", "busy-qnx", "busy cars: priority inheritance off vs on", 2, 1),
    ("chaos-stock-qnx", "chaos-locked-down", "every fault at once: stock vs locked down", 8, 1),
]
def crashed(name):
    lines = open(f"viz/sample/{name}.jsonl").read().splitlines()[1:]
    out = set()
    for line in lines:
        for i, c in enumerate(json.loads(line)["cars"]):
            if c.get("crashed"):
                out.add(c.get("id", i))
    return len(out)
bad = 0
def report(ok, text):
    global bad
    print(("PASS  " if ok else "FAIL  ") + text)
    bad += not ok
for key, what, a, b in CLAIMS:
    x, y = crashed(f"{key}-without"), crashed(f"{key}-with")
    report((x, y) == (a, b), f"{what}: {x} crashed without Relay, {y} with (README: {a} and {b})")
for off, on, what, a, b in PAIRS:
    x, y = crashed(off), crashed(on)
    report((x, y) == (a, b), f"{what}: {x} vs {y} crashed (README: {a} and {b})")
sys.exit(1 if bad else 0)
EOF

if [ "${1:-}" = "qnx" ]; then
  echo
  echo "== On QNX 8.0 cars"
  STATUS="$(./fleet/fleet.sh status 2>/dev/null)"
  if [[ "$STATUS" != *"car 1 running, reachable"* || "$STATUS" != *"car 2 running, reachable"* ]]; then
    echo "FAIL  QNX cars 1 and 2 are not running: start them with ./fleet/fleet.sh up 2"
    exit 1
  fi
  if ./fleet/run.sh --deploy >/tmp/relay-check-build.log 2>&1; then
    echo "PASS  car software builds with qcc for aarch64le (QNX SDP 8.0) and is on every car"
  else
    echo "FAIL  build or copy to the cars: see /tmp/relay-check-build.log"; FAILS=$((FAILS + 1))
  fi
  if [ -f runs/fleet/radio-net ]; then RADIO_KIND="network radio (radio_net, QNX io-sock)"; else RADIO_KIND="bench radio (carlink)"; fi
  UNAME="$(./fleet/fleet.sh ssh 1 'uname -a' 2>/dev/null | tr -d '\r')"
  if [[ "$UNAME" == "QNX "*" 8."* ]]; then
    echo "PASS  car 1 runs QNX: $UNAME"
  else
    echo "FAIL  car 1 does not report QNX 8"; FAILS=$((FAILS + 1))
  fi
  if ./fleet/conformance.sh >/tmp/relay-check-conformance.log 2>&1; then
    echo "PASS  protocol conformance on QNX over the $RADIO_KIND: $(grep -o 'conformance: [0-9]* passed, 0 failed' runs/conformance/car1.log | tail -1)"
  else
    echo "FAIL  protocol conformance: see runs/conformance/car1.log"; FAILS=$((FAILS + 1))
  fi
fi

echo
if [ "$FAILS" -eq 0 ]; then echo "ALL CHECKS PASSED"; else echo "$FAILS GROUP(S) FAILED"; fi
exit "$FAILS"
