#!/usr/bin/env bash
# Install QNX SDP 8.0 (plus its Linux x86_64 host tools) into ~/qnx800
# using QNX Software Center's command-line tool inside the build container.
# Prompts once for your myQNX credentials; the password is not echoed or saved.
#
# Optional: pass a license key from your QNX license email to add it directly:
#   ./deadline-detective/env/install-sdp.sh XXXX-XXXX-XXXX-XXXX-XXXX
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
"$HERE/qnx-env.sh" run true   # make sure the container exists and is running

read -rp  "myQNX email: " QUSER
read -rsp "myQNX password: " QPASS; echo

docker exec -it -e QUSER="$QUSER" -e QPASS="$QPASS" -e QKEY="${1:-}" qnx-build bash -lc '
  set -e
  CLT=~/qnxprojects/tools/qnxsoftwarecenter/qnxsoftwarecenter_clt
  clt() { "$CLT" -myqnx.user "$QUSER" -myqnx.password "$QPASS" "$@"; }

  echo "== 1/5 Syncing license keys from your myQNX account"
  clt -syncLicenseKeys
  if [ -n "$QKEY" ]; then
    echo "== Adding license key from command line"
    clt -addLicenseKey "$QKEY"
  fi
  echo "== 2/5 Activating license keys"
  clt -activateAll || true
  echo "== 3/5 License keys now on this machine:"
  "$CLT" -listLicenseKeys
  if [ -z "$(ls -A ~/.qnx/license 2>/dev/null)" ]; then
    echo "!! No license key was stored. Re-run with the key from your QNX license email:"
    echo "!!   ./deadline-detective/env/install-sdp.sh <license-key>   (run from ~/Silouza-Ventures/qnx-hackathon)"
    exit 2
  fi
  # -mirrorBaseline only fetches the baseline catalog, not the target/host
  # package repos it depends on, so do a full -mirror in the same run.
  echo "== 4/5 + 5/5 Mirroring all package metadata and installing SDP 8.0 into ~/qnx800 (several GB, takes a while)"
  clt -mirror -installBaseline com.qnx.qnx800 -destination ~/qnx800
  echo "== Done. Installed roots:"
  "$CLT" -listInstalledRoots
'
unset QPASS
