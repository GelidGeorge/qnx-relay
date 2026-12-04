#!/usr/bin/env bash
# Serve the replay page and recorded runs on http://127.0.0.1:8090 (standard-library Python).
#   viz/serve.sh                      then open the URL it prints
#   viz/serve.sh RUN_A RUN_B          print a URL that compares two runs (folder names in runs/)
set -euo pipefail
cd "$(dirname "$0")/.."
PORT="${PORT:-8090}"
if [ $# -ge 2 ]; then
  echo "open: http://127.0.0.1:$PORT/viz/index.html?a=../runs/$1/world.jsonl&b=../runs/$2/world.jsonl"
  echo "  3D: http://127.0.0.1:$PORT/viz/3d.html?a=../runs/$1/world.jsonl&b=../runs/$2/world.jsonl"
else
  echo "open: http://127.0.0.1:$PORT/viz/index.html   (drop world.jsonl files onto the page; 3D: viz/3d.html)"
fi
exec python3 -m http.server "$PORT" --bind 127.0.0.1
