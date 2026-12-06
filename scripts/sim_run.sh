#!/bin/sh
# SDL シミュレータをヘッドレスで起動してテストスクリプトを実行する。
#   scripts/sim_run.sh <script.txt> [データディレクトリ]
set -e
here="$(cd "$(dirname "$0")/.." && pwd)"
script="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
data="${2:-$(mktemp -d)}"
cd "$here/dist"
CPZDB_DIR="$data" CPZDB_TEST_SCRIPT="$script" SDL_VIDEODRIVER=offscreen timeout 120 ./cpzdb
