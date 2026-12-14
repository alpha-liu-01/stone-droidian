#!/bin/sh
# stone: give the Android container a libaudioclient.so whose
# AudioSystem::releaseAudioSessionId() returns at once (patch-libaudioclient.py).
# Halium's build waits forever there for an AudioFlinger this system does not
# have, so camera_service hung when a video recording was released, and the
# camera app with it (docs/roadmap-05-hardware.md item 15).
#
# Run by android-mount.service (ExecStartPost) after the Android image is
# mounted and before the container starts. The patch is made here from the
# image's own library and checked by hash; if the image ever changes, the
# library is left alone. Never fails the unit.
LIB=/var/lib/lxc/android/rootfs/system/lib64/libaudioclient.so
OUT=/run/stone/libaudioclient.so

findmnt -n "$LIB" > /dev/null && exit 0
mkdir -p /run/stone
if python3 -I /usr/lib/stone/patch-libaudioclient.py "$LIB" "$OUT.new"; then
    mv "$OUT.new" "$OUT"
    chmod 644 "$OUT"
    mount -o bind "$OUT" "$LIB" && echo "stone: patched libaudioclient.so bound into the container"
else
    rm -f "$OUT.new"
fi
exit 0
