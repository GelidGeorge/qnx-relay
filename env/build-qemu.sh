#!/usr/bin/env bash
# Build a locally patched qemu-system-aarch64 that boots QNX 8.0 under Apple's
# Hypervisor.framework (hvf) on Apple Silicon. The result goes to vm/qemu-src/build/.
#
# Why: stock QEMU (Homebrew 11.1.3 and v11.2.0-rc2) can't run the QNX aarch64
# QEMU image under hvf. See qemu-hvf-qnx.patch and docs/hvf-on-apple-silicon.md. The patch:
#   1. advertises ID_AA64PFR0_EL1.GIC=1 with QEMU's userspace GICv3, which QNX
#      startup-qemu-virt requires,
#   2. emulates LDR/STR with pre/post-index writeback on MMIO (ISV=0 data aborts),
#      which QNX startup uses to program the GIC distributor,
#   3. sleeps precisely on the vCPU thread for timed WFI, instead of using the main
#      loop's millisecond-granular g_poll() on macOS, which made every timer
#      wakeup about 1 ms late.
#
# This is a LOCAL EXPERIMENT and is NOT for upstream submission. QEMU's AGENTS.md
# doesn't allow AI-generated code in upstream contributions.
#
# Needs: Xcode command-line tools, Homebrew ninja, glib, pixman, pkgconf (Homebrew's
# qemu package pulls in the libraries). Downloads about 200 MB of QEMU source.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SRC="$ROOT/vm/qemu-src"
COMMIT=9751c62358073580cbf330a4df22077a7c6a407c   # v11.2.0-rc2

if [ ! -d "$SRC/.git" ]; then
  git clone --depth 1 --branch v11.2.0-rc2 https://gitlab.com/qemu-project/qemu.git "$SRC"
fi
cd "$SRC"
[ "$(git rev-parse HEAD)" = "$COMMIT" ] || { echo "unexpected QEMU commit in $SRC" >&2; exit 1; }
if git diff --quiet; then
  git apply "$HERE/qemu-hvf-qnx.patch"
fi
mkdir -p build && cd build
[ -f build.ninja ] || ../configure --target-list=aarch64-softmmu --enable-hvf \
  --disable-docs --disable-gtk --disable-sdl --disable-cocoa --disable-vnc \
  --disable-curses --disable-tools --disable-guest-agent
ninja qemu-system-aarch64
echo "built: $SRC/build/qemu-system-aarch64"
