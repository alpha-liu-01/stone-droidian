#!/bin/sh
# Assemble the package source: prepare.sh MESA_GIT_DIR WAYLAND_PROTOCOLS_TARBALL OUT_DIR
set -eu
HERE=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
MESA=$1; WP=$2; OUT=$3
COMMIT=fec8830e9c94b1d67f3d8469467d5529fb2978cd
WP_SHA=4460c20cfcf68b994a5ee206ed15fc19ad312f16c96075186e83b0e3f4aa48a5
[ "$(git -C "$MESA" rev-parse "$COMMIT^{commit}")" = "$COMMIT" ]
echo "$WP_SHA  $WP" | sha256sum -c -
mkdir -p "$OUT"
git -C "$MESA" archive --prefix=mesa-src/ "$COMMIT" | tar -x -C "$OUT"
for p in "$HERE"/patches/*.patch; do
    patch -d "$OUT/mesa-src" -p1 --quiet < "$p"
done
cp -r "$HERE/debian" "$OUT/mesa-src/"
cp "$WP" "$OUT/mesa-src/wayland-protocols-1.50.tar.xz"
echo "assembled $OUT/mesa-src"
