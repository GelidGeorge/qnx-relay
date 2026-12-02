#!/bin/sh
# On a QNX car: start the hardware link, then the driving program, for one run.
#   /tmp/relay/run_car.sh CAR_ID MODEL [SIM_IP]
# Output goes to /tmp/relay/car.log. Exits when the simulator ends the run.
ID=$1; MODEL=${2:-human}; SIM=${3:-10.0.2.2}
cd /tmp/relay || exit 1
slay -f carlink driver >/dev/null 2>&1
./carlink -i "$ID" -s "$SIM" &
waitfor /dev/vehicle/control 5 >/dev/null || { echo "carlink did not start"; exit 1; }
./driver -m "$MODEL"
wait
