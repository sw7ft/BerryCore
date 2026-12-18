#!/usr/bin/env bash
# Cross-build openport for BlackBerry Passport (QNX 8 / armle-v7) and package it.
# Run on toolchain-bb10, from the source directory:  bash build-openport.sh
# Output in dist/:
#   openport-passport-qnx8.tar.gz   unpack at / on the phone
#   util-openport-<version>.zip     for qpkg (same layout as BerryCore ports/)
set -euo pipefail

SRC_ROOT="$(cd "$(dirname "$0")" && pwd)"
BUILD_DIR="$SRC_ROOT/build/qnx"
DIST="$SRC_ROOT/dist"
PREFIX="accounts/1000/shared/misc"
VERSION="$(sed -n 's/^#define OPENPORT_VERSION "\(.*\)"/\1/p' "$SRC_ROOT/src/openport.h")"

source /root/bbndk/gcc9/bb10-gcc9/env.sh

CC="${QNX_ABI}-gcc"
STRIP="${QNX_ABI}-strip"
SYSROOT="$QNX_PREBUILT"
CFLAGS="-O2 -pipe -std=gnu99 -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -mcpu=cortex-a9 -mthumb -mfpu=neon-vfpv3 -mfloat-abi=softfp -Wall -Wextra"
LDFLAGS="-L$SYSROOT/usr/lib -Wl,-rpath-link,$SYSROOT/usr/lib"

rm -rf "$BUILD_DIR" "$DIST"
STAGE="$BUILD_DIR/stage"
PKG="$BUILD_DIR/pkg"
DOC="share/doc/openport"
mkdir -p "$STAGE/$PREFIX/bin" "$STAGE/$PREFIX/$DOC" "$PKG/bin" "$PKG/$DOC" "$DIST"

cd "$SRC_ROOT/src"
"$CC" $CFLAGS -o "$BUILD_DIR/openport" serial.c util.c openport.c uds.c main.c $LDFLAGS
"$STRIP" "$BUILD_DIR/openport"

# tarball
install -m 755 "$BUILD_DIR/openport" "$STAGE/$PREFIX/bin/openport"
ln -sf openport "$STAGE/$PREFIX/bin/openport-canlog"
for f in MANUAL.md README.md CHANGES.md; do
	install -m 644 "$SRC_ROOT/$f" "$STAGE/$PREFIX/$DOC/$f"
done
install -m 644 "$SRC_ROOT/share/openport/HELP.txt" "$STAGE/$PREFIX/$DOC/HELP.txt"
tar -C "$STAGE" --owner=0 --group=0 -czf "$DIST/openport-passport-qnx8.tar.gz" accounts

# qpkg zip
install -m 755 "$BUILD_DIR/openport" "$PKG/bin/openport"
ln -sf openport "$PKG/bin/openport-canlog"
cp "$STAGE/$PREFIX/$DOC/"* "$PKG/$DOC/"
(cd "$PKG" && zip -ry -q "$DIST/util-openport-$VERSION.zip" bin share)

echo
echo "=== BUILD OK: openport $VERSION ==="
"${QNX_ABI}-readelf" -h "$BUILD_DIR/openport" | grep -E 'Class|Machine|Flags'
ls -l "$DIST"
