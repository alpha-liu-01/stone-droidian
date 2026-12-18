#!/bin/sh
# Assemble the package source: prepare.sh OUT_DIR
# (this directory, and the phone-side sources from tools/convergence).
# OUT_DIR/stone-desktop-VERSION must not exist yet.
set -eu
HERE=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
T=$HERE/../../../tools/convergence
OUT=$1
V=$(sed -n '1s/^stone-desktop (\([^)]*\)).*/\1/p' "$HERE/debian/changelog")
D=$OUT/stone-desktop-$V
if [ -e "$D" ]; then echo "$D exists"; exit 1; fi
mkdir -p "$D"
cp -r "$HERE/debian" "$HERE/systemd" "$HERE/Makefile" "$HERE/stone-desktop" "$HERE/README" \
   "$HERE/30_stone-desktop.gschema.override" "$HERE/stonedesktop.py" "$HERE/stone-desktop-settings" \
   "$HERE/stone-desktop-settings.desktop" "$HERE/dconf-profile" "$D/"
cp "$T/stone-cast.c" "$T/stone-input.c" "$T/stone-input.h" "$T/stone-audio.c" "$T/stone-audio.h" \
   "$T/nested-run.sh" "$D/"
cp -r "$T/protocols" "$T/desktop" "$D/"
echo "assembled $D"
