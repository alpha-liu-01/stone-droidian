#!/bin/bash
# Packages what stone's vendor lends Android, for Andromeda's generic image
# (tools/waydroid/build.sh with WAYDROID_PROFILE=generic): Andromeda stacks
# /usr/lib/andromeda/overlay.d/stone/ over the image and adds
# /usr/lib/andromeda/props.d/stone.prop to Android's properties
# (docs/android-support-packaging.md).
#
# The files are what an image built with stone's profile
# (tools/waydroid/devices/stone.conf) has and the generic image lacks:
#   - the HIDL manifests of the host's camera provider and IR emitter, and the
#     AIDL one of its vibrator;
#   - Qualcomm's Codec2 store run from /vendor_extra: its init script, its
#     manifest (HIDL media.c2 1.0), its codec list and seccomp policies (links
#     and empty placeholders the script bind-mounts the host's files over);
#   - Android 14's libstagefright_bufferqueue_helper, which the store needs
#     (copied from the Android tree's VNDK 34 prebuilts, not kept in git);
#   - two properties.
# Nothing to compile, so built with dpkg-deb on the build computer, into $W/debs-stone/.
#
#   bash rootfs/packages/andromeda-config-stone/build.sh VERSION
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
W=${STONE_BUILD:-/run/media/alpha/YMTC/stone-droidian-build}
T=${WAYDROID_TREE:-/run/media/alpha/YMTC/waydroid-23.2-stone}
VERSION=${1:?usage: $0 VERSION}
PKG=andromeda-config-stone
DEVICE=stone
LIB=$T/prebuilts/vndk/v34/arm64/arch-arm-armv8-a/shared/vndk-core/libstagefright_bufferqueue_helper.so
[ -f "$LIB" ] || { echo "$LIB not found (set WAYDROID_TREE)" >&2; exit 1; }

mkdir -p "$W/tmp"
STAGE=$(mktemp -d "$W/tmp/$PKG.XXXXXX")
trap 'rm -r "$STAGE"' EXIT
D="$STAGE/root"
O="$D/usr/lib/andromeda/overlay.d/$DEVICE"
install -d "$D/DEBIAN" "$O" "$D/usr/lib/andromeda/props.d" "$D/usr/share/doc/$PKG"
cp -a "$HERE/overlay/." "$O/"
install -D -m 644 "$LIB" "$O/vendor/lib/c2-compat/libstagefright_bufferqueue_helper.so"
install -m 644 "$HERE/props.d/$DEVICE.prop" "$D/usr/lib/andromeda/props.d/"
# The host's free-memory reserve stock Android keeps on this phone (Qualcomm's
# post-boot script expects it; Halium never sets it), applied at once too
install -D -m 644 "$HERE/sysctl.d/60-stone-extra-free-kbytes.conf" "$D/usr/lib/sysctl.d/60-stone-extra-free-kbytes.conf"
cat >"$D/usr/share/doc/$PKG/copyright" <<'EOF'
The init script, manifests and property file: stone-droidian (rootfs/packages/andromeda-config-stone),
after giuliac-ut's and Waydroid's device tree switches.
vendor/lib/c2-compat/libstagefright_bufferqueue_helper.so: the Android Open Source Project's
VNDK 34 prebuilt (prebuilts/vndk/v34), Apache-2.0.
EOF
chmod -R u=rwX,go=rX "$D"
SIZE=$(du -sk "$D/usr" | cut -f1)
cat >"$D/DEBIAN/control" <<EOF
Package: $PKG
Version: $VERSION
Architecture: arm64
Maintainer: alpha-liu-01 <116528196+alpha-liu-01@users.noreply.github.com>
Installed-Size: $SIZE
Depends: andromeda (>= 0~git20261212.a475293+stone15)
Section: misc
Priority: optional
Description: stone's hardware for Android apps (Andromeda)
 What Xiaomi's stone (Redmi Note 12 5G, Halium 14) lends Android in Andromeda's
 generic image: the camera provider, the IR emitter and the vibrator from the
 host, and Qualcomm's hardware video codecs run from the host's vendor partition.
 Also the host's free-memory reserve (vm.extra_free_kbytes) that stock Android
 keeps on this phone.
EOF
cat >"$D/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = configure ]; then
	sysctl -q -p /usr/lib/sysctl.d/60-stone-extra-free-kbytes.conf 2>/dev/null || true
fi
EOF
chmod 755 "$D/DEBIAN/postinst"
mkdir -p "$W/debs-stone"
OUT="$W/debs-stone/${PKG}_${VERSION}_arm64.deb"
dpkg-deb --root-owner-group -Zzstd -z9 --build "$D" "$OUT"
(cd "$W/debs-stone" && sha256sum "$(basename "$OUT")" | tee -a SHA256SUMS)
