#!/bin/sh
# デバイス向けにビルドした dist/cpzdb から APPLaunch 用の .deb を作る。
#   CONFIG_DEFAULT_FILE=linux_cross_cp0_config_defaults.mk scons -j8
#   scripts/make_deb.sh            # => cpzdb_<version>-1_arm64.deb
set -e
cd "$(dirname "$0")/.."

VERSION="${VERSION:-0.1.0}"
MAINTAINER="${DEB_MAINTAINER:-cpzdb <noreply@example.com>}"
BIN=dist/cpzdb

if [ ! -x "$BIN" ]; then
    echo "dist/cpzdb がありません。先にデバイス向けにビルドしてください。" >&2
    exit 1
fi
if grep -q '^#define CONFIG_V9_5_LV_USE_SDL' build/config/global_config.h 2>/dev/null; then
    echo "dist/cpzdb は SDL シミュレータ版です。デバイス向け設定でビルドし直してください。" >&2
    exit 1
fi
if ! file "$BIN" | grep -q 'ARM aarch64'; then
    echo "dist/cpzdb が aarch64 の実行ファイルではありません。" >&2
    exit 1
fi

PKG=build/debian-cpzdb
ROOT=$PKG/usr/share/APPLaunch
rm -rf "$PKG"
mkdir -p "$PKG/DEBIAN" "$ROOT/bin" "$ROOT/applications" "$ROOT/share/images"

STRIP="${STRIP:-aarch64-linux-gnu-strip}"
command -v "$STRIP" >/dev/null 2>&1 || STRIP=strip
install -m 0755 "$BIN" "$ROOT/bin/cpzdb"
"$STRIP" "$ROOT/bin/cpzdb" 2>/dev/null || true
install -m 0644 APPLaunch/applications/cpzdb.desktop "$ROOT/applications/"
install -m 0644 APPLaunch/share/images/cpzdb_100.png APPLaunch/share/images/cpzdb_80.png "$ROOT/share/images/"

find "$PKG" -type d -exec chmod 755 {} +

cat > "$PKG/DEBIAN/control" <<CONTROL
Package: cpzdb
Version: $VERSION-1
Architecture: arm64
Maintainer: $MAINTAINER
Section: APPLaunch
Priority: optional
Description: HP 200LX style card database for M5Stack CardputerZero
 User defined fields, list and card views, views with sort and filter,
 find, notes, smart clips and CSV import/export.
CONTROL

OUT="cpzdb_${VERSION}-1_arm64.deb"
if command -v dpkg-deb >/dev/null 2>&1; then
    dpkg-deb --root-owner-group -b "$PKG" "$OUT"
else
    echo "dpkg-deb がありません" >&2
    exit 1
fi
echo "作成しました: $OUT"
