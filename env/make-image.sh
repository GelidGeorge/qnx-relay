#!/usr/bin/env bash
# Build the QNX 8.0 aarch64 disk image every car boots, with mkqnximage (QNX SDP 8.0).
# Output: ../vm/qemu-aarch64/output/{ifs.bin,disk-qemu} and an SSH key in ../vm/ssh/.
# Needs: the SDP installed (env/install-sdp.sh) and the QEMU target packages (env/install-pkgs.sh).
#
# Workspace layout (QNX_ROOT, the folder that holds this repo):
#   QNX_ROOT/qnx800   SDP            QNX_ROOT/relay  this repo
#   QNX_ROOT/.qnx     licence        QNX_ROOT/vm     generated: image, key, patched QEMU
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
mkdir -p "$ROOT/vm/ssh" "$ROOT/vm/qemu-aarch64"
[ -f "$ROOT/vm/ssh/id_ed25519" ] || ssh-keygen -q -t ed25519 -N "" -f "$ROOT/vm/ssh/id_ed25519" -C relay-fleet
"$HERE/qnx-env.sh" run 'source ~/qnx800/qnxsdp-env.sh >/dev/null && cd ~/qnxprojects/vm/qemu-aarch64 &&
  mkqnximage --type=qemu --arch=aarch64le --ip=dhcp --hostname=qnxtarget \
             --ssh-ident=$HOME/qnxprojects/vm/ssh/id_ed25519.pub --noprompt'
# Car maker's apps run as ordinary users. procnto -P 21: the kernel lets ordinary users use
# priorities 1-20 only (QNX's default allows up to 63, above every safety program on the
# car). The car's own programs (root) run above: io-sock 21, driver 30, relayd 45, carlink 50.
"$HERE/set-app-priority-ceiling.sh"
ls -l "$ROOT/vm/qemu-aarch64/output/ifs.bin" "$ROOT/vm/qemu-aarch64/output/disk-qemu"
