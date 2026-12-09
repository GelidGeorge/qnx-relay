#!/usr/bin/env bash
# Manage the QNX build container.
#   ./env/qnx-env.sh build   - build the image
#   ./env/qnx-env.sh shell   - open a shell in the container (creates it if needed)
#   ./env/qnx-env.sh run CMD - run a command in the container
#
# All QNX work lives in one folder on the host, the parent of this repository (override with
# QNX_ROOT):
#   $QNX_ROOT/qnx800  -> /home/dev/qnx800       SDP install
#   $QNX_ROOT/.qnx    -> /home/dev/.qnx         QNX license + Software Center state
#   $QNX_ROOT         -> /home/dev/qnxprojects  source, tools, installers
# No --privileged, no --net=host, no $HOME-wide mount.
set -euo pipefail

IMAGE=qnx800-lean
NAME=qnx-build
HERE="$(cd "$(dirname "$0")" && pwd)"
QNX_ROOT="${QNX_ROOT:-$(cd "$HERE/../.." && pwd)}"   # the folder that holds this repository

mounts=(
  -v "$QNX_ROOT/qnx800:/home/dev/qnx800"
  -v "$QNX_ROOT/.qnx:/home/dev/.qnx"
  -v "$QNX_ROOT:/home/dev/qnxprojects"
)

ensure_container() {
  if ! docker container inspect "$NAME" >/dev/null 2>&1; then
    docker create -it --name "$NAME" --platform linux/amd64 "${mounts[@]}" "$IMAGE"
  fi
  docker start "$NAME" >/dev/null
}

case "${1:-shell}" in
  build)
    docker build --platform linux/amd64 \
      --build-arg USER_UID="$(id -u)" --build-arg USER_GID="$(id -g)" \
      -t "$IMAGE" "$HERE"
    ;;
  shell)
    ensure_container
    docker exec -it "$NAME" bash -l
    ;;
  run)
    shift
    ensure_container
    docker exec "$NAME" bash -lc "$*"
    ;;
  rm)
    docker rm -f "$NAME"
    ;;
  *)
    echo "usage: $0 {build|shell|run CMD|rm}" >&2; exit 1
    ;;
esac
