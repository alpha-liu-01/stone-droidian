#!/bin/sh
# Runs in debos' fakemachine VM (chroot: false), like upstream's genzip.sh,
# but writes a bare ext4 image for userdata instead of a recovery zip.
# Feature flags follow upstream: no metadata_csum, 64bit or orphan_file, so
# older e2fsprogs and the 5.4 kernel accept it (orphan_file needs 5.15).
set -e
IMG="$ARTIFACTDIR/out/$1"
MNT="$ARTIFACTDIR/.stone-image"
SIZE_MB=$(( $(du -sm "$ROOTDIR" | awk '{print $1}') + 1024 ))

mkdir -p "$ARTIFACTDIR/out" "$MNT"
rm -f "$IMG"
truncate -s ${SIZE_MB}M "$IMG"
mkfs.ext4 -q -L userdata -O ^metadata_csum -O ^64bit -O ^orphan_file -F "$IMG"
mount -o loop "$IMG" "$MNT"
rsync --archive -H -A -X "$ROOTDIR"/ "$MNT"/
sync
umount "$MNT"
rmdir "$MNT"
e2fsck -fn "$IMG" >/dev/null
echo "stone: $IMG, ${SIZE_MB} MiB"
