# Relay

An open car-to-car message layer for QNX 8.0, and **ChainBreak**, a pile-up prevention
demo built on it. Every car is a real QNX 8.0 system (QEMU virtual machine); a world
simulator on the host provides roads, simulated lidar, fog and the radio between cars.

Work in progress for the QNX Global Hackathon 2026. See `docs/plan.md`.

- `fleet/` — run a fleet of QNX cars on one machine (`fleet.sh`), run a scenario on it (`run.sh`)
- `car/` — code that runs on each QNX car: `carlink` (the car's hardware as QNX devices), `relayd` (Relay at `/dev/relay`) and `driver` (with ChainBreak)
- `sim/` — world simulator (host)
- `viz/` — top-down replay in the browser (`viz/serve.sh RUN_A RUN_B` compares two runs)
- `env/` — QNX SDK container and the QEMU build for Apple Silicon
- `docs/` — design notes and results

License: Apache-2.0, except `env/qemu-hvf-qnx.patch` (GPL-2.0, see `env/QEMU-PATCH-LICENSE.md`).
