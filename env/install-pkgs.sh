#!/usr/bin/env bash
# Install extra QNX packages into the existing ~/qnx800 SDP install.
# Prompts once for your myQNX credentials; the password is not echoed or saved.
#
# With no arguments it installs what the aarch64 QEMU go/no-go image needs:
#   startup-qemu-virt, virtio block and network drivers.
# Or pass package ids yourself:
#   ./deadline-detective/env/install-pkgs.sh com.qnx.qnx800.target.foo,com.qnx.qnx800.target.bar
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
"$HERE/qnx-env.sh" run true   # make sure the container exists and is running

PKGS="${1:-com.qnx.qnx800.target.qemuvirt,com.qnx.qnx800.target.driver.virtio.devb,com.qnx.qnx800.target.net.devsvirtio,com.qnx.qnx800.target.driver.virtio.startup}"

read -rp  "myQNX email: " QUSER
read -rsp "myQNX password: " QPASS; echo

docker exec -it -e QUSER="$QUSER" -e QPASS="$QPASS" -e PKGS="$PKGS" qnx-build bash -lc '
  set -e
  CLT=~/qnxprojects/tools/qnxsoftwarecenter/qnxsoftwarecenter_clt
  echo "== Installing: $PKGS"
  "$CLT" -myqnx.user "$QUSER" -myqnx.password "$QPASS" -mirror \
         -installPackage "$PKGS" -destination ~/qnx800
  echo "== Done. Installed roots:"
  "$CLT" -offline -destination ~/qnx800 -listInstalledRoots
'
unset QPASS
