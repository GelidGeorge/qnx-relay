# QNX 8.0 aarch64 under Apple's Hypervisor: what had to be patched, and the timing (2026-11-29)

**Result:** QNX 8.0 boots under Apple's Hypervisor (hvf) on the Mac using a locally patched QEMU. A 1 kHz loop runs with about 100 µs of period jitter, and kernel tracing works.

Paths that start with `vm/` are in the working folder beside this repository (the QEMU
build, the disk image and the SSH key); they are not part of the repository.

Host: Apple Silicon Mac, macOS 27. Build: QNX SDP 8.0 in the `qnx-build` amd64 container (Rosetta).

## What works

| Step | Status | Notes |
|---|---|---|
| SDP 8.0 install | done | `com.qnx.qnx800` baseline, plus `target.qemuvirt`, `driver.virtio.devb`, `driver.virtio.startup` (`env/install-pkgs.sh`) |
| Image build | done | `mkqnximage --type=qemu --arch=aarch64le --ip=dhcp --ssh-ident=...` in `vm/qemu-aarch64` |
| Boot under hvf | done | `vm/boot-qemu.sh -d`: patched QEMU, `virt,gic-version=3`, `-accel hvf,kernel-irqchip=off`, `-cpu host`, 2 CPUs; "Startup complete" in about 2 s |
| Boot under TCG | done | fallback with stock Homebrew QEMU (`QEMU_ACCEL=tcg`) |
| SSH | done | user-mode net, `localhost:2222`, key in `vm/ssh/`; helper `vm/tssh.sh` |
| Cross-compile + run | done | `qcc -Vgcc_ntoaarch64le` hello-world prints `QNX 8.0.0 ... cpus=2` |
| Kernel trace | done | `tracelogger -n 2` on target, host `traceprinter` decodes it (2,853 events under hvf) |

## Why stock QEMU can't run QNX under hvf, and the local patch

Patched QEMU: v11.2.0-rc2 plus `env/qemu-hvf-qnx.patch`, built by `env/build-qemu.sh` into `vm/qemu-src/build/`. **This is a local experiment and not for upstream.** QEMU's `AGENTS.md` doesn't allow AI-generated code in upstream contributions.

1. **GIC field in ID_AA64PFR0_EL1.** QNX `gic_v3_initialize` checks `ID_AA64PFR0_EL1 & 0xf000000`. If it's zero, startup falls back to memory-mapped GIC CPU-interface callouts and asserts on GICv3 (`ASSERT(... gicc_paddr_base != ~0)`). A bare-metal probe (`vm/probe/`) read the register:
   - TCG: `0x...21110022`, so GIC=1.
   - Homebrew QEMU 11.1.3 under hvf: `0x...10110011` in every configuration, so GIC=0.
   - v11.2.0-rc2 sets GIC=1 only with Apple's in-kernel vGIC.

   The patch sets it with QEMU's userspace GICv3 as well. ICC_* accesses are already trapped and emulated in that mode.
2. **Apple's in-kernel vGIC doesn't work with QNX.** With `kernel-irqchip=on`, startup gets through, but the kernel hangs in the interrupt-mask callout polling GICR RWP (bit 3), which never clears. Those accesses are handled inside macOS, so QEMU can't fix them. Hence `kernel-irqchip=off`.
3. **MMIO with writeback (ISV=0).** QNX startup programs `GICD_IPRIORITYR` with `str w3, [x0], #4` (`0xb8004403`). Writeback forms give no instruction syndrome, so stock QEMU hits `assert(isv)`. The patch decodes GPR LDR/STR (immediate, pre/post-indexed) itself and updates the base register.
4. **Timer wakeups about 1 ms late.** A halted vCPU is woken by a main-loop timer, and on macOS the main loop's poll falls back to `g_poll()` with millisecond timeouts. The patch sleeps precisely on the vCPU thread instead (`nanosleep` slices, with QEMU's global lock released, checking for other work), then re-enters the guest so hvf delivers the vtimer itself.

hvf configurations that fail without the patch:
- GICv2: `HVF does not support GICv2 emulation`.
- `virt-8.2` (GICv2): `Assertion failed: (isv)`.

## Timing (`codelab/jitter.c`)

The test runs at SCHED_FIFO priority 50 with absolute `clock_nanosleep`, 3,000 wakeups per run. *Late* is measured from the requested absolute time. *Period jitter* is the largest change in lateness between consecutive wakeups. Host load average was 4–7.

| Setup | Period | Mean late | Max late | Max period jitter |
|---|---|---|---|---|
| TCG, stock QEMU | 1 ms | 1.3–1.6 ms | 12–15 ms | (not measured) |
| hvf, patch steps 1–3 only | 1 ms | 0.95–1.05 ms | 5.9–6.6 ms | (not measured) |
| hvf, guest CPUs kept busy (no WFI) | 1 ms | 0.10 ms | 0.40 ms | (not measured) |
| **hvf, full patch** | **1 ms** | 0.3–0.96 ms (tick phase) | 0.4–1.1 ms | **~0.1 ms** in 3 of 4 runs, 1 ms once |
| hvf, full patch | 10 ms | 0.9–1.0 ms | 14–15 ms | 13–14 ms (about 10 of 3,000 wakeups) |

The steady 0.3–1 ms of lateness comes from QNX's 1 ms clock tick. Absolute timers fire on tick boundaries, so the start phase sets the offset. Real hardware behaves the same way. What matters for a periodic loop is the variation, about 100 µs.

## Remaining risk

There are occasional spikes of 10–25 ms, mostly in longer idle periods (10 ms loop), about 0.3–1% of wakeups. They're probably the host: macOS scheduling while other work runs. Raising the vCPU threads' QoS to user-interactive didn't clearly help, so that change was dropped. Mitigations:
- For recorded runs, keep the Mac otherwise idle.
- Let the analyzer label a miss with no guest-side cause in the trace as "host/hypervisor interference" rather than blaming a task.
