#!/usr/bin/env bash
# Terminal shots for the video (docs/video-shots.md): each prints only what the shot needs.
#   tools/video-shot.sh fleet      stop the fleet, then boot 8 QNX cars ("fleet up in 12 s")
#   tools/video-shot.sh pidin      during a run (./demo.sh in another terminal): Relay's
#                                  processes and threads on car 1, with their priorities
#   tools/video-shot.sh selftest   on car 1: Relay is killed, apps reconnect (about 12 ms)
#   tools/video-shot.sh forge      a hacked car forges warnings: without, then with signing
# Needs the fleet up (except "fleet") and the car software deployed (./fleet/run.sh --deploy).
set -euo pipefail
cd "$(dirname "$0")/.."
FLEET=fleet/fleet.sh
K="-k /tmp/relay/fleet.key"

case "${1:-}" in
  fleet)
    $FLEET down >/dev/null 2>&1 || true
    $FLEET up 8
    ;;
  pidin)
    echo "waiting for a run on car 1..."
    show() { $FLEET ssh 1 'pidin -f bNhpJ' 2>/dev/null | grep -E "thread name|relayd|driver|carlink|maker_a"; }
    for _ in $(seq 1 120); do show | grep -q relayd && break; sleep 0.5; done
    show
    ;;
  selftest)
    $FLEET ssh 1 'cd /tmp/relay && for p in relay_guard relayd driver carlink; do slay -f $p >/dev/null 2>&1; done
      (./carlink -i 1 -s 10.0.2.2 >/dev/null 2>&1 &); waitfor /dev/vehicle/control 5 >/dev/null
      (./relay_guard ./relayd -k /tmp/relay/fleet.key >/dev/null 2>&1 &); waitfor /dev/relay 5 >/dev/null
      ./relay_selftest -r; s=$?
      slay -f relay_guard relayd carlink >/dev/null 2>&1; exit $s'
    ;;
  forge)
    for mode in unsigned signed; do
      opts=""; [ "$mode" = signed ] && opts="$K"
      echo "== car 8 is hacked and forges \"stopped object ahead\" warnings on a clear road, $( [ "$mode" = signed ] && echo "Relay's signing ON" || echo "no signing")"
      RELAY_OPTS="$opts" ATTACK_CAR=8 ATTACK_S=4 ./fleet/run.sh sim/scenarios/clear_road.json "video-forge-$mode" human+relay >/dev/null 2>&1
      python3 - "runs/video-forge-$mode" <<'EOF'
import glob, json, re, sys
d = sys.argv[1]
frames = [json.loads(l) for l in open(d + "/world.jsonl")][1:]
hard = sorted({c["id"] for f in frames for c in f["cars"] if c["cmd"] < -3 and not c["crashed"]})
logs = "".join(open(p).read() for p in glob.glob(d + "/car*.log"))
dropped = sum(int(x) for x in re.findall(r"(?:bad signatures|changed on the way|replays) dropped (\d+)", logs))
print(f"   cars braking hard for nothing: {len(hard)} {hard if hard else ''}")
print(f"   forged messages dropped by the cars: {dropped}")
EOF
    done
    ;;
  *) sed -n '2,8p' "$0"; exit 1 ;;
esac
