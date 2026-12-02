#!/bin/sh
# On a QNX car: start the hardware link, then the driving program, for one run.
#   /tmp/relay/run_car.sh CAR_ID MODEL [SIM_IP]
# MODEL: human | aeb (no Relay), human+relay | aeb+relay (Relay + ChainBreak)
# Environment: RELAY_OPTS  extra relayd options (e.g. -k /tmp/relay/fleet.key, -I, -n)
#              MAKER_OPTS  if set, also run Maker A's app with these options ("-" = defaults)
#              ATTACK_S    if set, this car is hacked: relay_spoof forges warnings after ATTACK_S s
#              KILL_RELAYD_S  if set, kill relayd (SIGKILL) after that many seconds (restart test)
#              TRACE_SECS  if set, record a QNX kernel trace for that many seconds to
#                          /dev/shmem/relay.kev (tracelogger)
# Output goes to /tmp/relay/car.log. Exits when the simulator ends the run.
ID=$1; MODEL=${2:-human}; SIM=${3:-10.0.2.2}
cd /tmp/relay || exit 1
slay -f carlink relay_guard relayd driver maker_a relay_spoof >/dev/null 2>&1
if [ -n "${TRACE_SECS:-}" ]; then
  rm -f /dev/shmem/relay.kev
  tracelogger -w -k 32 -b 1024 -s "$TRACE_SECS" -f /dev/shmem/relay.kev >/dev/null 2>&1 &
fi
./carlink -i "$ID" -s "$SIM" &
waitfor /dev/vehicle/control 5 >/dev/null || { echo "carlink did not start"; exit 1; }
case "$MODEL" in
  *+relay)
    ./relay_guard ./relayd ${RELAY_OPTS:-} &          # restarts relayd if it ever dies
    waitfor /dev/relay 5 >/dev/null || { echo "relayd did not start"; exit 1; }
    if [ -n "${MAKER_OPTS:-}" ]; then
      [ "$MAKER_OPTS" = "-" ] && MAKER_OPTS=""
      ./maker_a $MAKER_OPTS &
    fi
    [ -n "${ATTACK_S:-}" ] && ./relay_spoof "$ATTACK_S" &
    [ -n "${KILL_RELAYD_S:-}" ] && (sleep "$KILL_RELAYD_S"; slay -s KILL -f relayd) &
    ./driver -m "${MODEL%+relay}" -r
    sleep 1; slay -f maker_a >/dev/null 2>&1 ;;
  *)
    ./driver -m "$MODEL" ;;
esac
wait
