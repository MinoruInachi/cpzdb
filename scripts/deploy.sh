#!/bin/sh
# .deb を CardputerZero に転送してインストールする。
#   scripts/deploy.sh pi@192.168.x.x [cpzdb_0.1.0-1_arm64.deb]
set -e
cd "$(dirname "$0")/.."
TARGET="$1"
DEB="${2:-$(ls -t cpzdb_*_arm64.deb 2>/dev/null | head -1)}"
if [ -z "$TARGET" ] || [ -z "$DEB" ]; then
    echo "使い方: $0 ユーザー@ホスト [パッケージ.deb]" >&2
    exit 1
fi
scp "$DEB" "$TARGET:/tmp/"
ssh -t "$TARGET" "sudo dpkg -i /tmp/$(basename "$DEB")"
echo "インストールしました。ランチャーに「CPZDB」が数秒で現れます。"
