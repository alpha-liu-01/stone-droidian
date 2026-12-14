#!/bin/sh
# Stage 2: header v3 boot images for Droidian on sunstone
# (docs/roadmap-02-boot.md). Builds only; flashes nothing, and does not
# build vendor_boot (crDroid 14's stays on the phone).
#
#   sh boot/build.sh [boot|trace|logs|disk|all]     default: all
#
# Output in $STONE_BUILD/out/boot/ (default /run/media/alpha/YMTC/
# stone-droidian-build/out/boot/):
#   boot-droidian.img        boot/init: the normal image
#   boot-droidian-trace.img  boot/init + init-trace: log snapshots, then
#                            reboot to the bootloader after 20 minutes
#   boot-droidian-logs.img   init-logs: report + dmesg + pstore over USB serial
#   boot-droidian-disk.img   init-disk: journal dumped to text, userdata as a
#                            read-only USB disk
#
# Inputs, each pinned by SHA256: kernel #23 from the build drive, and from the
# stone-ut checkout ($STONE_UT) busybox, the two out-of-tree modules, and
# UBports' recovery ramdisk as merged into stone-ut's flashed boot image.
# Kernel #23 is stone-ut's #21 (crDroid 42e99ef7, kernel/patches/0001-0015,
# the same .config) plus kernel/patches/0016; its exported symbols and CRCs
# are #21's, so #21's modules load (docs/roadmap-05-hardware.md item 16).
set -eu
umask 022
HERE=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
ROOT=$(dirname "$HERE")
STONE_UT=${STONE_UT:-"$HOME/Documents/GitHub/stone-ut"}
W=${STONE_BUILD:-/run/media/alpha/YMTC/stone-droidian-build}
OUT="$W/out/boot"

KERNEL="$W/out/kernel/Image-23"
KERNEL_SHA=a5484b7de8fa787af92a4cee56e7eff9297b462a9ef75fb39aedbc058b8d8228
BUSYBOX="$STONE_UT/third_party/busybox-aarch64/busybox"
BUSYBOX_SHA=999cb969d09093a71716cfc747bb53cdada3f332c05eb5046c56e0f66a4d6d22
VHCI="$STONE_UT/kernel/build-14/drivers/bluetooth/hci_vhci.ko"
VHCI_SHA=570d60445cf721feedfe7c01ed732e7ce987b65163bdcec88a62820512092d2b
NTSYNC="$STONE_UT/kernel/build-14/ntsync/ntsync.ko"
NTSYNC_SHA=b8da858639b436b8a1f25c90f2674168deaf7a580c1589a501f05ac34c715f35
# stone-ut's boot image flashed and tested with kernel #21 (stone-ut
# docs/roadmap-release.md item 21); its ramdisk carries /ramdisk-recovery.img.
UT_BOOT="$STONE_UT/out/halium14/boot-ut-b9d58a69.img"
UT_BOOT_SHA=b9d58a694f18c97a6da75ae8c70003b9a55d4845beefa4004e8177f1b3dc94ed
RECOVERY_SHA=cd3d753624b57e5a4fcf7849cc2adee151c060d55e2c2b90c2de327ab22cb2ef
CC=${CC:-"$STONE_UT/third_party/toolchain/gcc-13.3.0-nolibc/aarch64-linux/bin/aarch64-linux-gcc"}

# The vendor_boot command line ends in "ro"; systemd would remount /
# read-only, so "rw" comes last. Halium runs Android without SELinux policy.
# AppArmor stays as on Ubuntu Touch (Droidian masks apparmor.service, so no
# profiles load); the kernel is the same, and this is the command line it was
# tested with. snd_usb_audio.index: -2 is a slot mask without slot 0, so a
# USB audio card present at boot never takes card 0 from the built-in card.
CMDLINE="rw splash selinux=0 security=apparmor apparmor=1 snd_usb_audio.index=-2,-2,-2,-2,-2,-2,-2,-2"

check() { # file sha256
    [ -f "$1" ] || { echo "error: $1 missing" >&2; exit 1; }
    [ "$(sha256sum < "$1" | cut -d' ' -f1)" = "$2" ] || {
        echo "error: $1 is not the pinned build ($2)" >&2; exit 1; }
}
check "$KERNEL" "$KERNEL_SHA"
check "$BUSYBOX" "$BUSYBOX_SHA"
check "$VHCI" "$VHCI_SHA"
check "$NTSYNC" "$NTSYNC_SHA"
check "$UT_BOOT" "$UT_BOOT_SHA"
for t in lz4 cpio fakeroot gzip python3; do
    command -v "$t" >/dev/null || { echo "error: $t not found" >&2; exit 1; }
done

STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
mkdir -p "$OUT"

# Recovery ramdisk out of stone-ut's boot image (only that one file).
python3 "$ROOT/tools/mkbootimg/unpack_bootimg.py" --boot_img "$UT_BOOT" \
    --out "$STAGE/ut" > /dev/null
mkdir -p "$STAGE/ut/rd"
lz4 -dc "$STAGE/ut/ramdisk" | (cd "$STAGE/ut/rd" && cpio -i --quiet ramdisk-recovery.img)
check "$STAGE/ut/rd/ramdisk-recovery.img" "$RECOVERY_SHA"

# Statically linked, no libc; only the debug images use it.
"$CC" -nostdlib -static -fno-builtin -O2 -o "$STAGE/reboot-bootloader" \
    "$HERE/reboot-bootloader.c"

build() { # mode
    mode=$1
    R="$STAGE/root-$mode"
    rm -rf "$R"
    mkdir -p "$R/bin"
    cp "$BUSYBOX" "$R/bin/busybox"
    chmod 755 "$R/bin/busybox"
    for app in sh mount umount switch_root sleep mkdir grep sed cat cp echo \
               ls head ln dmesg chroot chmod sync rm gzip cpio tail cut mv cmp tr; do
        ln -s busybox "$R/bin/$app"
    done
    cmdline=$CMDLINE
    case "$mode" in
    boot|trace)
        install -m 755 "$HERE/init" "$R/init"
        install -m 644 "$HERE/vendor-fixups.py" "$R/stone-vendor-fixups.py"
        install -m 644 "$STAGE/ut/rd/ramdisk-recovery.img" "$R/ramdisk-recovery.img"
        mkdir -p "$R/stone-modules"
        install -m 644 "$VHCI" "$R/stone-modules/hci_vhci.ko"
        install -m 644 "$NTSYNC" "$R/stone-modules/ntsync.ko"
        if [ "$mode" = trace ]; then
            install -m 755 "$HERE/init-trace" "$R/stone-init-trace"
            install -m 755 "$STAGE/reboot-bootloader" "$R/reboot-bootloader"
            cmdline="$cmdline printk.devkmsg=on"
            img=boot-droidian-trace.img
        else
            img=boot-droidian.img
        fi
        ;;
    logs)
        install -m 755 "$HERE/init-logs" "$R/init"
        img=boot-droidian-logs.img
        ;;
    disk)
        install -m 755 "$HERE/init-disk" "$R/init"
        install -m 755 "$STAGE/reboot-bootloader" "$R/reboot-bootloader"
        img=boot-droidian-disk.img
        ;;
    *) echo "usage: $0 [boot|trace|logs|disk|all]" >&2; exit 1 ;;
    esac
    # The Android 14 vendor ramdisk only has first_stage_ramdisk/ and lib/.
    mkdir -p "$R/proc" "$R/sys" "$R/dev" "$R/tmp" "$R/config" "$R/newroot" \
        "$R/userdata" "$R/mnt/pstore"
    # Fixed times, so the same inputs give the same image.
    fakeroot -- sh -c '
        set -e
        cd "$1"
        mknod -m 600 dev/console c 5 1
        mknod -m 666 dev/null c 1 3
        find . -exec touch -h -d "@$2" {} +
        find . -print0 | LC_ALL=C sort -z | cpio --null -o -H newc -R 0:0 --reproducible --quiet
    ' sh "$R" "${SOURCE_DATE_EPOCH:-1797120000}" > "$STAGE/ramdisk-$mode.cpio"
    # Legacy LZ4 frame, as the stone-ut images use.
    lz4 -l -9 -q -f "$STAGE/ramdisk-$mode.cpio" "$STAGE/ramdisk-$mode.lz4"

    python3 "$ROOT/tools/mkbootimg/mkbootimg.py" \
        --header_version 3 \
        --os_version 14.0.0 \
        --os_patch_level 2024-12 \
        --kernel "$KERNEL" \
        --ramdisk "$STAGE/ramdisk-$mode.lz4" \
        --cmdline "$cmdline" \
        --base 0 \
        --kernel_offset 0x8000 \
        --ramdisk_offset 0x01000000 \
        --tags_offset 0x100 \
        --pagesize 4096 \
        -o "$OUT/$img"
    size=$(stat -c %s "$OUT/$img")
    # boot_a and boot_b are 128 MiB.
    [ "$size" -le 134217728 ] || { echo "error: $img is $size bytes, over 128 MiB" >&2; exit 1; }
    (cd "$OUT" && sha256sum "$img" > "$img.sha256")
    echo "$OUT/$img  $size bytes  $(cut -d' ' -f1 "$OUT/$img.sha256")"
}

MODE=${1:-all}
if [ "$MODE" = all ]; then
    for m in boot trace logs disk; do build "$m"; done
else
    build "$MODE"
fi
