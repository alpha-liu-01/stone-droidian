#!/bin/bash
# Packages stone's Waydroid images (tools/waydroid/build.sh: Android 16, LineageOS 23.2) for
# Andromeda: /usr/share/andromeda-images/system.img and vendor.img, Andromeda's preinstalled path.
# Provides the andromeda-system-image and andromeda-vendor-image that andromeda pre-depends on, in
# place of FuriLabs' andromeda-system-33 and andromeda-vendor-33 (Android 13, docs/android-apps.md).
# Nothing to compile, so built with dpkg-deb on the build computer, into $W/debs-stone/.
#
#   bash rootfs/packages/andromeda-images-stone/build.sh VERSION
#     VERSION like 16.0+lineage23.2.20261216+stone1
#   PKG=andromeda-images IMAGES=$W/waydroid-images-generic bash .../build.sh VERSION
#     the generic images (WAYDROID_PROFILE=generic), for a device whose
#     andromeda-config-<device> package supplies its HALs
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
W=${STONE_BUILD:-/run/media/alpha/YMTC/stone-droidian-build}
T=${WAYDROID_TREE:-/run/media/alpha/YMTC/waydroid-23.2-stone}
IMAGES=${IMAGES:-$W/waydroid-images}
VERSION=${1:?usage: $0 VERSION (like 16.0+lineage23.2.20261216+stone1)}
PKG=${PKG:-andromeda-images-stone}

(cd "$IMAGES" && sha256sum -c --quiet SHA256SUMS)
STAGE=$(mktemp -d "$W/tmp/$PKG.XXXXXX")
trap 'rm -r "$STAGE"' EXIT
D="$STAGE/root"
install -d "$D/DEBIAN" "$D/usr/share/andromeda-images" "$D/usr/share/doc/$PKG"
cp --reflink=auto "$IMAGES/system.img" "$IMAGES/vendor.img" "$D/usr/share/andromeda-images/"
cp "$IMAGES/SHA256SUMS" "$D/usr/share/doc/$PKG/"
# What the images were built from: the tree's manifest revision and the patches on top
{
	echo "Built by stone-droidian tools/waydroid/build.sh from $T"
	echo "stone-droidian: $(git -C "$ROOT" rev-parse --short HEAD)$(git -C "$ROOT" diff --quiet HEAD -- tools/waydroid || echo ' (with uncommitted changes to tools/waydroid)')"
	echo "Waydroid vendor tree: $(cat "$T/.waydroid-patches-applied" 2>/dev/null || echo unknown)"
	echo "giuliac-ut patches:"; ls "$T/.giuliac-patches-applied" | sed 's/^/  /'
	echo "stone patches:"; ls "$T/.stone-patches-applied" | sed 's/^/  /'
} >"$D/usr/share/doc/$PKG/build-info.txt"
cat >"$D/usr/share/doc/$PKG/copyright" <<'EOF'
The images are built from LineageOS 23.2 and Waydroid's vendor tree (Apache-2.0 and other
licences of the Android Open Source Project and LineageOS), with no Google apps or Widevine.
Sources: https://github.com/LineageOS, https://github.com/waydroid; the patches on top are in
stone-droidian's tools/waydroid/patches/ and giuliac-ut's tools/waydroid/patches/.
EOF
SIZE=$(du -sk "$D/usr" | cut -f1)
cat >"$D/DEBIAN/control" <<EOF
Package: $PKG
Version: $VERSION
Architecture: arm64
Maintainer: stone-droidian <stone@localhost>
Installed-Size: $SIZE
Provides: andromeda-system-image, andromeda-vendor-image
Conflicts: andromeda-system-image, andromeda-vendor-image
Replaces: andromeda-system-image, andromeda-vendor-image
Section: misc
Priority: optional
$(if [ "$PKG" = andromeda-images-stone ]; then cat <<'DESC'
Description: Android 16 images for Andromeda on stone
 Waydroid's Android 16 images (LineageOS 23.2, no Google apps) built for a
 Halium 14 host, Xiaomi's stone on Droidian: the host's HIDL services through
 host_hwbinder, the vendor's Adreno driver from /vendor_extra.
DESC
else cat <<'DESC'
Description: Android 16 images for Andromeda on Droidian
 Waydroid's Android 16 images (LineageOS 23.2, no Google apps) for Halium
 hosts: the host's HIDL and AIDL services through host_hwbinder and
 host_binder, the vendor's GPU driver from /vendor_extra. Which of the host's
 HALs Android uses comes from the device's andromeda-config package.
DESC
fi)
EOF
mkdir -p "$W/debs-stone"
OUT="$W/debs-stone/${PKG}_${VERSION}_arm64.deb"
dpkg-deb --root-owner-group -Zzstd -z9 --build "$D" "$OUT"
(cd "$W/debs-stone" && sha256sum "$(basename "$OUT")" | tee -a SHA256SUMS)
