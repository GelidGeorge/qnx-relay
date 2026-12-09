# Codelab: run a fleet of QNX 8.0 computers at full speed on an Apple Silicon Mac

**Time:** about 90 minutes (most of it downloads and builds).
**You'll end up with:** eight QNX 8.0 virtual machines running at once on one Mac, under
Apple's own hypervisor instead of slow software emulation. Each one boots in about 12 seconds.
They answer a 100 Hz control loop with about 1 ms round trip and run a 1 kHz timer with
about 0.1 ms of jitter.

**Why this matters:** most people run QNX on a Mac with QEMU's software emulation (TCG),
because QEMU's Apple Hypervisor support (hvf) can't boot the QNX image. Software
emulation works, but timer wakeups arrive 1–15 ms late, which hides exactly the
real-time behaviour you want to study on QNX. This codelab shows why hvf fails, fixes it
with a small local QEMU patch, and measures the difference.

> The QEMU patch is a local experiment, GPL-2.0 like QEMU, kept in its own file
> (`env/qemu-hvf-qnx.patch`, licence note in `env/QEMU-PATCH-LICENSE.md`). It is not
> submitted upstream.

## What you need

- An Apple Silicon Mac (M1 or later), macOS 14+, 16 GB of memory for 8 cars.
- Docker Desktop (the QNX SDP host tools are Linux x86-64; they run under Rosetta).
- Homebrew: `brew install qemu ninja glib pixman pkgconf` (stock `qemu` is used for the
  software-emulation comparison and supplies the libraries).
- A free myQNX account and a **QNX Everywhere** licence key for QNX SDP 8.0.

Folder layout used throughout (the workspace holds the repo):

```
workspace/            <- QNX_ROOT
  relay/              <- this repository
  qnx800/  .qnx/      <- created by step 1 (SDP and licence)
  vm/                 <- created by steps 2-4 (image, SSH key, patched QEMU)
```

## Step 1: QNX SDP 8.0 in a container

```bash
cd workspace/relay
./env/qnx-env.sh build          # small Ubuntu image with the SDP's host dependencies
./env/install-sdp.sh            # asks for your myQNX login; installs SDP 8.0 into ../qnx800
./env/install-pkgs.sh           # QEMU virt target packages (startup-qemu-virt, virtio drivers)
```

The container mounts only `workspace/`. Check it:
`./env/qnx-env.sh run 'source ~/qnx800/qnxsdp-env.sh && qcc -V 2>&1 | head -3'`.

## Step 2: build the QNX image

```bash
./env/make-image.sh
```

This runs `mkqnximage --type=qemu --arch=aarch64le --ip=dhcp` and installs a fresh SSH key
(`../vm/ssh/`). Output: `../vm/qemu-aarch64/output/ifs.bin` (kernel + startup) and `disk-qemu`.

## Step 3: watch stock QEMU fail under hvf (5 minutes, optional but instructive)

```bash
cd ../vm/qemu-aarch64/output
qemu-system-aarch64 -machine virt,gic-version=3 -accel hvf -cpu host -m 1G -nographic \
  -kernel ifs.bin -drive file=disk-qemu,format=raw,if=none,id=d0 -device virtio-blk-device,drive=d0
```

Depending on the QEMU version you will see one of these:

1. **Startup asserts about the GIC.** QNX's `startup-qemu-virt` reads the CPU register
   `ID_AA64PFR0_EL1`. Its GIC field says whether the CPU can talk to the interrupt
   controller through system registers. Under hvf, stock QEMU reports 0, so QNX falls back
   to a memory-mapped interface that GICv3 doesn't have, and asserts.
2. **`Assertion failed: (isv)`.** QNX startup programs the interrupt controller with
   `str w3, [x0], #4`, a store that also advances the address register. For that form,
   the CPU doesn't report which register was being stored (ISV = 0), and QEMU's hvf code
   assumes it always does.
3. **A hang right after startup (with Apple's in-kernel interrupt controller,
   `kernel-irqchip=on`).** The QNX kernel waits for a "register write pending" bit that
   Apple's emulation never clears. That happens inside macOS, out of QEMU's reach.

Software emulation boots fine (`-accel tcg -cpu cortex-a57`), just slowly. Keep that
command for step 6.

## Step 4: build the patched QEMU

```bash
cd workspace/relay
./env/build-qemu.sh             # clones QEMU v11.2.0-rc2, applies the patch, builds (~10 min)
```

The patch (`env/qemu-hvf-qnx.patch`, one file: `target/arm/hvf/hvf.c`) does four things:

| # | Problem | Fix |
|---|---|---|
| 1 | GIC field reads 0 | Always advertise `ID_AA64PFR0_EL1.GIC = 1`. With QEMU's own GICv3 (`kernel-irqchip=off`) the system-register accesses are already trapped and emulated, so the claim is true. |
| 2 | Stores and loads with writeback give no syndrome | Decode the instruction itself (load/store register, immediate, pre- or post-indexed), do the access, update the base register. |
| 3 | Apple's in-kernel interrupt controller hangs QNX | Use QEMU's userspace GICv3: `-accel hvf,kernel-irqchip=off`. |
| 4 | Every timer wakeup about 1 ms late | When the guest waits for an interrupt (WFI) with a timer due, macOS QEMU wakes it from the main loop, whose poll has millisecond resolution. The patch sleeps precisely on the virtual CPU's own thread instead (short `nanosleep` slices, lock released, still reacting to other work). |

## Step 5: boot one QNX computer, then a fleet

```bash
./fleet/fleet.sh up 1           # boots car 1 under hvf; SSH on 127.0.0.1:2301
./fleet/fleet.sh ssh 1 'uname -a; pidin info | head -3'
./fleet/fleet.sh down
./fleet/fleet.sh up 8           # eight cars: each its own QEMU, same image (snapshot=on)
./fleet/fleet.sh status
```

Each car gets 1 CPU and 512 MB. The shared disk image is opened with `snapshot=on`, so
every car writes to a throwaway copy. Inside each car, the Mac is reachable at `10.0.2.2`.
Expected: `fleet up in 12 s`, and all 8 cars together using about 25% of one Mac core when idle.

## Step 6: measure what you gained

Cross-compile and run the 1 kHz timer test on a car:

```bash
./env/qnx-env.sh run 'source ~/qnx800/qnxsdp-env.sh && cd ~/qnxprojects/relay/codelab && qcc -Vgcc_ntoaarch64le -O2 -o jitter jitter.c'
./fleet/fleet.sh cp 1 codelab/jitter /tmp/jitter
./fleet/fleet.sh ssh 1 /tmp/jitter
```

Then the same with `FLEET_ACCEL=tcg ./fleet/fleet.sh up 1` (stock QEMU, software emulation).
Our results (3,000 wakeups, SCHED_FIFO 50):

| Setup | Mean late | Worst late | Period-to-period jitter |
|---|---|---|---|
| Software emulation (TCG) | 1.3–1.6 ms | 12–15 ms | large |
| hvf, fixes 1–3 only | ~1 ms | 6 ms | ~1 ms |
| **hvf, all four fixes** | 0.3–0.96 ms (QNX 1 ms tick phase) | 0.4–1.1 ms | **~0.1 ms** |

And the fleet round trip (`fleet-timing/`: simulator on the Mac → car → simulator, 100 Hz, 10 s):

```bash
./env/qnx-env.sh run 'source ~/qnx800/qnxsdp-env.sh && make -C ~/qnxprojects/relay/fleet-timing'
for i in $(seq 1 8); do ./fleet/fleet.sh cp $i fleet-timing/build/ping_car /tmp/ping_car; done
python3 fleet-timing/fleet_timing.py 8 10 100 &
for i in $(seq 1 8); do ./fleet/fleet.sh ssh $i "/tmp/ping_car $i" & done; wait
```

| Setup | Round trip median / 99th / max | Lost |
|---|---|---|
| 8 cars, hvf | 0.65 / 1.12 / 1.93 ms | 0 of 8,000 |
| 2 cars, software emulation | 1.7 / 6.5 / 17.3 ms | 0 of 2,000 |

## Step 7: see the kernel's view (tracelogger)

```bash
./fleet/fleet.sh ssh 1 'tracelogger -n 2 -f /dev/shmem/t.kev'
mkdir -p runs && scp -P 2301 -i ../vm/ssh/id_ed25519 -o StrictHostKeyChecking=no root@localhost:/dev/shmem/t.kev runs/
./env/qnx-env.sh run 'source ~/qnx800/qnxsdp-env.sh && traceprinter -f ~/qnxprojects/relay/runs/t.kev' > runs/t.txt
grep THRUNNING runs/t.txt | head
```

`fleet/run.sh` does this for you during a scenario (`TRACE_CAR=1`). `tools/trace_report.py`
in this repo turns a decoded trace into a plain-language report of thread priorities and
waits. See `docs/results.md` for how we used it to prove priority inheritance at work.

## Troubleshooting

- **Cars not reachable after a heavy test:** a program spinning above `sshd`'s priority
  starves the login. `./fleet/fleet.sh down` and boot again (the disks are throwaway).
- **`make: Clock skew detected`:** the container clock trails the Mac's. `fleet/run.sh
  --deploy` always rebuilds (`make -B`).
- **Occasional 10–25 ms timer spikes:** host scheduling on macOS. Keep the Mac otherwise
  idle when measuring. A QNX kernel trace tells host delays (no guest thread waiting for
  the CPU) apart from guest ones.
- **No Apple Silicon?** Everything runs with `FLEET_ACCEL=tcg` and stock QEMU, just with
  fewer cars and more jitter.
