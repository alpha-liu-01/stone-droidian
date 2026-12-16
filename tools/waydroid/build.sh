#!/bin/bash
# Builds stone's Waydroid images (Android 16, LineageOS 23.2: system.img and vendor.img) for
# Andromeda/Waydroid on Droidian (docs/android-apps.md). The tree is giuliac-ut's: Waydroid's
# dev/lineage-23.2 tree with Waydroid's patches, then giuliac-ut's patches (their build
# switches, set below for stone), then stone's (tools/waydroid/patches/stone/):
#   - system/libhwbinder, system/libhidl, system/tools/hidl, frameworks/base: Waydroid's
#     host_hwbinder lookup from its Android 13 patch set (base-patches-33), ported: stone's
#     vendor (Android 14) offers its allocator, IR, camera and Codec2 as HIDL, and Android 16's
#     patch set only passes AIDL services through; external/tinyxml2 (its host HAL list) allowed
#     in the APEXes that carry libhidlbase
#   - frameworks/native: epoll_pwait fallback (no epoll_pwait2 on the 5.4 kernel)
#   - system/core: a tmpfs on /metadata for aconfigd
#   - lineage-sdk: no DMA-BUF warning when ION is there
#   - vendor/extra, device/waydroid/waydroid: build switches for the GNSS HAL and host HIDL HALs;
#     propwatch (vendor/extra/propwatch), which Andromeda's statechange server waits on;
#     MinimalHome (vendor/extra/MinimalHome) in place of Trebuchet
#   - hardware/waydroid: hwcomposer fixes for phosh (no window for a task just removed;
#     calibration without mapping a window; waydroid.blacklist_apps read again when it
#     changes, so the home app gets no window)
# Runs on the build computer, no container.
#
#   WAYDROID_TREE=... bash tools/waydroid/build.sh setup|sync   giuliac-ut's steps, for a fresh tree
#   WAYDROID_TREE=... bash tools/waydroid/build.sh build        patches once, then the images,
#                                                               copied to $W/waydroid-images/
#
# The tree used so far is a copy-on-write copy of giuliac-ut's (cp -a --reflink=always), so the two
# phones' builds and patches stay apart: /run/media/alpha/YMTC/waydroid-23.2-stone.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
W=${STONE_BUILD:-/run/media/alpha/YMTC/stone-droidian-build}
T=${WAYDROID_TREE:-/run/media/alpha/YMTC/waydroid-23.2-stone}
GIULIAC_UT=${GIULIAC_UT:-$(cd "$ROOT/.." && pwd)/giuliac-ut}
JOBS=${JOBS:-$(nproc)}
# Stone's cores run 32-bit ARM code: the product with 32-bit app support
DEVICE=${WAYDROID_DEVICE:-waydroid_arm64}
[ -f "$GIULIAC_UT/tools/waydroid/build.sh" ] || { echo "giuliac-ut not found at $GIULIAC_UT (set GIULIAC_UT)" >&2; exit 1; }

# Applies each patch in $1/<project path with / as _>/ once, recording it in $T/$2/
apply_patches() {
	local src=$1 marks=$2 dir proj p mark
	mkdir -p "$marks"
	for dir in "$src"/*/; do
		proj=$(basename "$dir" | tr _ /)
		for p in "$dir"*.patch; do
			mark="$marks/$(basename "$dir")-$(basename "$p")"
			[ -f "$mark" ] && continue
			echo "$(basename "$marks"): $(basename "$p") on $proj"
			git -C "$proj" am -q "$p"
			touch "$mark"
		done
	done
}

lunch_stone() {
	export TARGET_USE_MESA=false ANDROID_USE_GAPPS=false ANDROID_USE_WIDEVINE=false
	# Graphics: Qualcomm's HIDL allocator 4.0 from the host (host_hwbinder), and the mapper 4.0
	# loaded from /vendor_extra (libhidl's host lookup); no AIDL allocator on this vendor
	export WAYDROID_HOST_QTI_GRALLOC4=false
	# The vibrator is AIDL (host_binder); the IR emitter and the camera provider (legacy/0)
	# HIDL (host_hwbinder). The host's camera apps and Android's share that provider, one at a
	# time, as on giuliac-ut
	export WAYDROID_HOST_AIDL_HALS="vibrator"
	export WAYDROID_HOST_HIDL_HALS="ir camera"
	# The host's GNSS HAL is Droidian's (geoclue). Android gets an AIDL GNSS HAL served from the
	# host instead, fed by geoclue: Andromeda's andromeda-gnss-bridge.py (giuliac-ut's bridge,
	# ported). Android waits for it at boot, so the image needs Andromeda +stone10 or later.
	export WAYDROID_HOST_HIDL_NO_GNSS=true
	export WAYDROID_HOST_GNSS_BRIDGE=true
	# Bluetooth and NFC are Droidian's (BlueZ; NFC is hidden on this SKU)
	export WAYDROID_NO_BLUETOOTH=true WAYDROID_NO_NFC=true
	# One volume, the host's; PulseAudio streams kept over underruns (giuliac-ut's switches)
	export WAYDROID_FIXED_VOLUME=true WAYDROID_PULSE_MEDIA_ROLE=multimedia WAYDROID_PULSE_IGNORE_UNDERRUN=true
	# Hardware codecs: the host's Qualcomm Codec2 store run in the container from /vendor_extra
	# (giuliac-ut's switch). Stone's is a 32-bit Android 11 build declaring HIDL media.c2 1.0
	# (stone's device patch 0002); its codec list and target variant are holi's
	export WAYDROID_HOST_QTI_C2=true
	export WAYDROID_HOST_QTI_C2_CODECS=media_codecs_holi.xml
	export WAYDROID_HOST_QTI_C2_TARGET_VARIANT=_holi
	export WAYDROID_HOST_QTI_C2_ARCH=arm
	export WAYDROID_HOST_QTI_C2_HIDL_VERSION=1.0
	# and it needs Android 14's libstagefright_bufferqueue_helper (stone's device patch 0003)
	export WAYDROID_HOST_QTI_C2_COMPAT_VNDK=34
	# A home activity with nothing in it instead of Trebuchet (stone's vendor/extra patch):
	# each app has its own window on phosh, so Android's home screen is never seen
	export WAYDROID_MINIMAL_HOME=true

	source vendor/lineage/vars/aosp_target_release
	target="lineage_${DEVICE}-${aosp_target_release}-userdebug"
	echo "lunch $target"
	set +u; lunch "$target"; set -u
}

case "${1:-}" in
setup|sync)
	WAYDROID_TREE="$T" bash "$GIULIAC_UT/tools/waydroid/build.sh" "$1"
	;;
build)
	cd "$T"
	[ -d .repo ] || { echo "$T is not a repo checkout" >&2; exit 1; }
	set +u; source build/envsetup.sh; set -u
	# Waydroid's patches once (with giuliac-ut's rebased replacements), as giuliac-ut does
	if [ ! -f .waydroid-patches-applied ]; then
		cp -v -r "$GIULIAC_UT/tools/waydroid/patches/base-patches-36/." vendor/extra/waydroid-patches/base-patches-36/
		set +u; apply-waydroid-patches; set -u
		git -C vendor/extra rev-parse HEAD >.waydroid-patches-applied
	fi
	apply_patches "$GIULIAC_UT/tools/waydroid/patches/giuliac" "$T/.giuliac-patches-applied"
	apply_patches "$ROOT/tools/waydroid/patches/stone" "$T/.stone-patches-applied"

	lunch_stone
	make systemimage vendorimage -j"$JOBS"
	mkdir -p "$W/waydroid-images"
	cp -v out/target/product/"$DEVICE"/system.img out/target/product/"$DEVICE"/vendor.img "$W/waydroid-images/"
	(cd "$W/waydroid-images" && sha256sum system.img vendor.img | tee SHA256SUMS)
	;;
module)
	# One module with the same settings, for trying a change on the phone before
	# rebuilding the images (copy the result into the container's overlay)
	shift
	cd "$T"
	set +u; source build/envsetup.sh; set -u
	lunch_stone
	make "$@" -j"$JOBS"
	;;
*)
	echo "usage: WAYDROID_TREE=... bash $0 setup|sync|build|module MODULE..." >&2
	exit 1
	;;
esac
