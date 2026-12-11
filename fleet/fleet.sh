#!/usr/bin/env bash
# Run a fleet of QNX 8.0 cars, one QEMU virtual machine per car, on this Mac.
#
#   ./fleet/fleet.sh up [N]           boot N cars (default 4) in the background
#                                     FLEET_RADIO=net: each car also gets a network radio
#                                     card (vtnet0) on a shared air (tools/radio_air.py)
#   ./fleet/fleet.sh down             stop all cars
#   ./fleet/fleet.sh status           show which cars are running and reachable
#   ./fleet/fleet.sh ssh I 'cmd'      run a command on car I (1..N)
#   ./fleet/fleet.sh cp I file dest   copy a file to car I
#   ./fleet/fleet.sh each 'cmd'       run a command on every running car
#   ./fleet/fleet.sh list             print the numbers of the running cars
#
# Every car boots the same QNX image (built by mkqnximage in vm/qemu-aarch64).
# The disk is opened with snapshot=on, so each car writes to its own throwaway
# copy and the shared image is never changed.
#
# Networking: each car has QEMU user-mode networking. Inside a car, the Mac is
# reachable at 10.0.2.2, which is how cars talk to the world simulator (sim/).
# Car I's SSH is forwarded to 127.0.0.1:(2300+I).
#
# Acceleration: hvf (Apple Hypervisor) with the locally patched QEMU from
# env/build-qemu.sh. Without it, or with FLEET_ACCEL=tcg, cars run under TCG
# (software emulation, any host; slower and timing is noisier).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/.." && pwd)"
ROOT="$(cd "$REPO/.." && pwd)"
IMG="${FLEET_IMAGE:-$ROOT/vm/qemu-aarch64/output}"
KEY="${FLEET_KEY:-$ROOT/vm/ssh/id_ed25519}"
RUN="$REPO/runs/fleet"
PATCHED="$ROOT/vm/qemu-src/build/qemu-system-aarch64"
BASE_PORT=2300
AIR_PORT=17700     # FLEET_RADIO=net: the shared air; car I's radio uses AIR_PORT+I

if [ -z "${FLEET_ACCEL:-}" ]; then
  if [ -x "$PATCHED" ]; then FLEET_ACCEL=hvf; else FLEET_ACCEL=tcg; fi
fi
if [ "$FLEET_ACCEL" = hvf ]; then
  QEMU_BIN="${QEMU_BIN:-$PATCHED}"; ACCEL="hvf,kernel-irqchip=off"; CPU=host
else
  QEMU_BIN="${QEMU_BIN:-qemu-system-aarch64}"; ACCEL=tcg; CPU=cortex-a57
fi
SSH_OPTS=(-i "$KEY" -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null
          -o LogLevel=ERROR -o ConnectTimeout=3)

running_cars() {
  for f in "$RUN"/car*.pid; do
    [ -e "$f" ] || continue
    kill -0 "$(cat "$f")" 2>/dev/null && basename "$f" .pid | sed 's/car//'
  done | sort -n
}

boot_car() {
  local i=$1 port=$((BASE_PORT + $1))
  local mac; mac=$(printf '52:54:00:ca:00:%02x' "$i")
  rm -f "$RUN/car$i.out"
  # FLEET_RADIO=net: a second network card, the car's radio, on the shared air
  # (tools/radio_air.py). Added last so the other devices keep their places.
  local radio_nic=()
  [ "${FLEET_RADIO:-}" = net ] && radio_nic=(
    -netdev "dgram,id=net1,local.type=inet,local.host=127.0.0.1,local.port=$((AIR_PORT + i)),remote.type=inet,remote.host=127.0.0.1,remote.port=$AIR_PORT"
    -device "virtio-net-device,netdev=net1,mac=$(printf '52:54:00:cc:00:%02x' "$i")")
  "$QEMU_BIN" \
    -machine virt,gic-version=3 -accel "$ACCEL" -cpu "$CPU" \
    -smp "${FLEET_SMP:-1}" -m "${FLEET_MEM:-512M}" \
    -kernel "$IMG/ifs.bin" \
    -drive "file=$IMG/disk-qemu,format=raw,if=none,id=drv0,snapshot=on" \
    -device virtio-blk-device,drive=drv0 \
    -netdev "user,id=net0,hostfwd=tcp:127.0.0.1:$port-:22" \
    -device "virtio-net-device,netdev=net0,mac=$mac" \
    -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-device,rng=rng0 \
    ${radio_nic[@]+"${radio_nic[@]}"} \
    -nographic -monitor none -serial "file:$RUN/car$i.out" \
    -pidfile "$RUN/car$i.pid" \
    </dev/null >"$RUN/car$i.stderr" 2>&1 &
}

car_ssh() { local i=$1; shift; ssh -p $((BASE_PORT + i)) "${SSH_OPTS[@]}" root@localhost "$@"; }

case "${1:-status}" in
  up)
    n="${2:-4}"; mkdir -p "$RUN"
    [ -n "$(running_cars)" ] && { echo "cars already running: $(running_cars | xargs); run 'down' first"; exit 1; }
    t0=$(date +%s)
    if [ "${FLEET_RADIO:-}" = net ]; then
      python3 "$REPO/tools/radio_air.py" "$AIR_PORT" $((AIR_PORT + 1)) "$n" >"$RUN/air.log" 2>&1 &
      echo $! > "$RUN/air.pid"; echo "$n" > "$RUN/radio-net"
    else
      rm -f "$RUN/radio-net"
    fi
    for i in $(seq 1 "$n"); do boot_car "$i"; done
    echo "booting $n cars ($FLEET_ACCEL), waiting for SSH..."
    for i in $(seq 1 "$n"); do
      for _ in $(seq 1 120); do car_ssh "$i" true 2>/dev/null && break; sleep 0.5; done
      if car_ssh "$i" true 2>/dev/null; then echo "  car $i up (ssh port $((BASE_PORT + i)))"
      else echo "  car $i NOT reachable, see $RUN/car$i.out"; fi
    done
    echo "fleet up in $(( $(date +%s) - t0 )) s"
    ;;
  down)
    for i in $(running_cars); do kill "$(cat "$RUN/car$i.pid")" && echo "car $i stopped"; done
    rm -f "$RUN"/car*.pid
    [ -f "$RUN/air.pid" ] && kill "$(cat "$RUN/air.pid")" 2>/dev/null && echo "radio air stopped"
    rm -f "$RUN/air.pid" "$RUN/radio-net"
    ;;
  status)
    for i in $(running_cars); do
      if car_ssh "$i" true 2>/dev/null; then echo "car $i running, reachable"; else echo "car $i running, no SSH"; fi
    done
    ;;
  list) running_cars ;;
  ssh)  i="$2"; shift 2; car_ssh "$i" "$@" ;;
  cp)   scp -q -P $((BASE_PORT + $2)) "${SSH_OPTS[@]}" "$3" "root@localhost:$4" ;;
  each) shift; for i in $(running_cars); do car_ssh "$i" "$@" | sed "s/^/[car $i] /" & done; wait ;;
  *) sed -n '2,10p' "$0"; exit 1 ;;
esac
