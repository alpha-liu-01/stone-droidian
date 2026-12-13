#!/bin/sh
# Off-device check of boot/init (docs/roadmap-02-boot.md item 4).
# Boots the ramdisk of out/boot/boot-droidian.img, as built, inside debos'
# fakemachine VM against a GPT test disk: the stage 1 root filesystem as
# userdata, and a liblp super holding crDroid 14's real vendor and odm.
# Then runs Droidian's android-mount step. Results: $STONE_BUILD/boot-test/results/.
# Needs Docker and /dev/kvm, like rootfs/build.sh. Touches no phone.
set -eu
HERE=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
ROOT=$(dirname "$HERE")
STONE_UT=${STONE_UT:-"$HOME/Documents/GitHub/stone-ut"}
W=${STONE_BUILD:-/run/media/alpha/YMTC/stone-droidian-build}
T="$W/boot-test"
IMG="$W/out/boot/boot-droidian.img"
[ -f "$IMG" ] || { echo "error: $IMG missing; run sh boot/build.sh boot" >&2; exit 1; }

rm -rf "$T"
mkdir -p "$T"
python3 "$ROOT/tools/mkbootimg/unpack_bootimg.py" --boot_img "$IMG" --out "$T/unpacked" > /dev/null
lz4 -dc "$T/unpacked/ramdisk" > "$T/ramdisk-boot.cpio"
# The system python: make-disk.py needs os.copy_file_range (reflinks on btrfs).
/usr/bin/python3 -I "$HERE/test/make-disk.py" "$T/disk.img" "$W/out/stone-droidian-rootfs.img" \
    "$STONE_UT/out/halium14/stock/vendor.img" "$STONE_UT/out/halium14/stock/odm.img"
cp "$HERE/test/vm-test.sh" "$HERE/test/boot-test.yaml" "$T/"
mkdir -p "$W/tmp"
docker run --rm --name stone-boot-test \
    --user "$(id -u):$(id -g)" --group-add "$(getent group kvm | cut -d: -f3)" \
    --device /dev/kvm \
    -e TMPDIR=/scratch -v "$W/tmp:/scratch" \
    -v "$T:/recipes" -w /recipes \
    godebos/debos:latest --cpus=8 --memory=8G --scratchsize=20G boot-test.yaml \
    > "$T/debos.log" 2>&1 || { echo "debos failed, see $T/debos.log" >&2; exit 1; }
rm -f "$T/disk.img"
tail -n 5 "$T/results/vm-test.log"
