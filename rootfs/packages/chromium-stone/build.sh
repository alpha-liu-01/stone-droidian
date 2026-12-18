#!/bin/sh
# Build Chromium for stone's external desktop: an arm64 cross build on an x86-64
# host, with the droidmedia video decoder (README.md).
#
#   build.sh [TARGET]      TARGET default: chrome (also e.g. obj/media/filters/filters/droid_video_decoder.o)
#
# STONE_BUILD  work directory (default /run/media/alpha/YMTC/stone-droidian-build);
#              Chromium is checked out in $STONE_BUILD/chromium/src (README.md), and
#              $STONE_BUILD/chromium/droidmedia-sysroot has Droidian's libdroidmedia-dev
#              (include/droidmedia/*.h, lib/libdroidmedia.a)
set -eu
HERE=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
W=${STONE_BUILD:-/run/media/alpha/YMTC/stone-droidian-build}
C=$W/chromium
export PATH=$C/depot_tools:$PATH DEPOT_TOOLS_METRICS=0
cd "$C/src"
"$HERE/apply-droidmedia.sh" "$C/src" "$C/droidmedia-sysroot"
mkdir -p out/arm64
cmp -s "$HERE/args.gn" out/arm64/args.gn || cp "$HERE/args.gn" out/arm64/args.gn
gn gen out/arm64
autoninja -C out/arm64 "${1:-chrome}"
