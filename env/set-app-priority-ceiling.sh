#!/usr/bin/env bash
# Rebuild the car's boot image (ifs.bin) with procnto -P CEILING: ordinary (non-root)
# processes may only use priorities 1 to CEILING-1. Called by make-image.sh; safe to rerun.
#   env/set-app-priority-ceiling.sh [CEILING]     (default 21; QNX's default is 64)
set -euo pipefail
CEILING="${1:-21}"
HERE="$(cd "$(dirname "$0")" && pwd)"
BUILD="$HERE/../../vm/qemu-aarch64/output/build/ifs.build"
[ -f "$BUILD" ] || { echo "no $BUILD: run env/make-image.sh first"; exit 1; }
# drop any earlier -P, then add ours after the procnto name
sed -E -i.bak -e '/procnto-smp-instr/ s/ -P [0-9]+s?//' -e "/procnto-smp-instr/ s/(procnto-smp-instr)/\\1 -P $CEILING/" "$BUILD"
grep -o 'procnto-smp-instr.*' "$BUILD"
"$HERE/qnx-env.sh" run 'source ~/qnx800/qnxsdp-env.sh >/dev/null && cd ~/qnxprojects/vm/qemu-aarch64 &&
  mkifs -o output output/build/ifs.build output/ifs.bin'
echo "ifs.bin rebuilt: ordinary users limited to priorities 1-$((CEILING - 1)); restart the fleet to use it"
