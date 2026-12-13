#!/bin/sh
# On a QNX-enabled car: start the hardware link, then the driving program, for one run.
#   /tmp/relay/run_car.sh CAR_ID MODEL [SIM_IP]
# MODEL: human | aeb (no Relay), human+relay | aeb+relay (Relay + ChainBreak),
#        lab-dut | lab-tester (conformance test: device under test / tester, no driving)
# Environment: RELAY_OPTS  extra relayd options (e.g. -k /tmp/relay/fleet.key, -I, -n)
#              DRIVER_OPTS extra driver options (e.g. -E: never escape to the shoulder;
#                          a scenario car's "driver_opts" are added, e.g. -P 25: overtakes)
#              MAKER_OPTS  if set, also run Maker A's app with these options ("-" = defaults)
#              ATTACK_S    if set, this car is hacked: relay_spoof forges warnings after ATTACK_S s
#              ATTACK_OPTS extra relay_spoof options for that (e.g. -c /tmp/relay/rogue: forge with
#                          a self-made certificate, against cars running relayd -c)
#              REVOKED     certificate numbers every car stops trusting (relayd -c), e.g. 1008
#              RECORD      if set, relay_spoof records a genuine signed warning to /tmp/relay/recorded.bin
#              REPLAY_S    if set, relay_spoof replays that recording after REPLAY_S s
#              TAMPER_S    if set, relay_spoof re-sends genuine messages with changed fields after TAMPER_S s
#              LIE_S       if set, this car is hacked AND holds the key: signed false warnings after LIE_S s
#              FAKE_S      if set, the same, answering every lane-change request with a fake ACCEPT
#              CAR_MODEL   if set, overrides MODEL for this car (an old car without Relay: human)
#              CHAOS_S     if set, "crash everything" on this car after CHAOS_S s (relay_chaos;
#                          CHAOS_OPTS: which faults, default all)
#              KILL_RELAYD_S  if set, kill relayd (SIGKILL) after that many seconds (restart test)
#              ADVISOR_OPTS extra advisor options (e.g. -I: no priority inheritance)
#              APP         if set, also run this command here (in /tmp/relay, after relayd starts):
#                          an app of your own, e.g. the Relay codelab's "./ask keep 40"
#              TRACE_SECS  if set, record a QNX kernel trace for that many seconds to
#                          /dev/shmem/relay.kev (tracelogger)
#              RADIO       net: the radio is radio_net on the car's network radio card (vtnet0,
#                          192.168.77.CAR_ID), through QNX's network stack; carlink runs with -R.
#                          Otherwise carlink's /dev/radio (the simulator carries the frames).
# Output goes to /tmp/relay/car.log. Exits when the simulator ends the run.
ID=$1; MODEL=${CAR_MODEL:-${2:-human}}; SIM=${3:-10.0.2.2}
cd /tmp/relay || exit 1
# stop a previous run's programs, users of the devices first and carlink last
for p in relay_bench relay_conformance relay_chaos relay_spoof convoy maker_a driver advisor relay_guard relayd radio_net carlink; do slay -f "$p" >/dev/null 2>&1; done
if [ -n "${TRACE_SECS:-}" ]; then
  rm -f /dev/shmem/relay.kev
  tracelogger -w -k 32 -b 1024 -s "$TRACE_SECS" -f /dev/shmem/relay.kev >/dev/null 2>&1 &
fi
[ -d certs ] && echo "${REVOKED:-}" | tr ', ' '\n\n' > certs/revoked     # the revocation list for this run
if [ "${RADIO:-}" = net ]; then
  # the car's radio card: the network card that is not the link to the simulator
  ifconfig vtnet0 192.168.77."$ID" netmask 255.255.255.0 up || { echo "no radio card (vtnet0)"; exit 1; }
  ./radio_net -a 192.168.77."$ID" -p 45 &
  waitfor /dev/radio 5 >/dev/null || { echo "radio_net did not start"; exit 1; }
  ./carlink -i "$ID" -s "$SIM" -R &
else
  ./carlink -i "$ID" -s "$SIM" &
fi
waitfor /dev/vehicle/control 5 >/dev/null || { echo "carlink did not start"; exit 1; }
# the risk advisor (decide.h): its own process at a low priority; the driver uses it with -A
./advisor ${ADVISOR_OPTS:-} &
case "$MODEL" in
  lab-dut)        # conformance test: relayd and an app reporting what it delivers
    ./relay_guard ./relayd ${RELAY_OPTS:-} &
    waitfor /dev/relay 5 >/dev/null || { echo "relayd did not start"; exit 1; }
    ./relay_conformance -l "${LAB_S:-40}"
    slay -f relay_guard relayd >/dev/null 2>&1 ;;
  lab-tester)     # conformance test: another car on the raw radio, no relayd here
    sleep 2
    ./relay_conformance -k /tmp/relay/fleet.key ${CONF_OPTS:-}; echo "conformance exit status $?" ;;
  *+relay)
    ./relay_guard ./relayd ${RELAY_OPTS:-} &          # restarts relayd if it ever dies
    waitfor /dev/relay 5 >/dev/null || { echo "relayd did not start"; exit 1; }
    if [ -n "${MAKER_OPTS:-}" ]; then
      [ "$MAKER_OPTS" = "-" ] && MAKER_OPTS=""
      # a car maker's app runs as an ordinary user: it may share data over Relay, but
      # it lacks the QNX ability "relay/safety", so it can never send a safety message
      on -u qnxuser ./maker_a $MAKER_OPTS &
    fi
    [ -n "${ATTACK_S:-}" ] && ./relay_spoof ${ATTACK_OPTS:-} "$ATTACK_S" &
    [ -n "${RECORD:-}" ] && ./relay_spoof -w /tmp/relay/recorded.bin &
    [ -n "${REPLAY_S:-}" ] && ./relay_spoof -p /tmp/relay/recorded.bin "$REPLAY_S" &
    [ -n "${TAMPER_S:-}" ] && ./relay_spoof -t "$TAMPER_S" &
    [ -n "${LIE_S:-}" ] && ./relay_spoof -l "$LIE_S" &
    [ -n "${FAKE_S:-}" ] && ./relay_spoof -a "$FAKE_S" &
    [ -n "${CHAOS_S:-}" ] && ./relay_chaos ${CHAOS_OPTS:-} "$CHAOS_S" &
    [ -n "${APP:-}" ] && (eval "$APP") &
    [ -n "${KILL_RELAYD_S:-}" ] && (sleep "$KILL_RELAYD_S"; slay -s KILL -f relayd) &
    ./driver -m "${MODEL%+relay}" -r ${DRIVER_OPTS:-}
    sleep 1; slay -f maker_a >/dev/null 2>&1; slay -f convoy >/dev/null 2>&1 ;;
  *)
    ./driver -m "$MODEL" ${DRIVER_OPTS:-}
    ;;
esac
slay -f advisor >/dev/null 2>&1; slay -f radio_net >/dev/null 2>&1   # in every mode: a helper left running would keep this script waiting
wait
