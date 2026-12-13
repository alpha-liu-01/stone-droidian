#!/bin/sh
# Runs inside debos' fakemachine VM (x86_64, root), from boot/test.sh.
# Boots boot/init from the built ramdisk against test/disk.img as far as
# switch_root, then runs Droidian's own android-mount step on the result.
# arm64 code runs through qemu-user binfmt, registered inside the VM only.
set -eu
T=${RECIPEDIR:-/recipes}
OUT="$T/results"
rm -rf "$OUT"
mkdir -p "$OUT"
exec > "$OUT/vm-test.log" 2>&1
set -x

modprobe loop || true
modprobe dm_mod || true
if [ ! -e /proc/sys/fs/binfmt_misc/qemu-aarch64 ]; then
    mountpoint -q /proc/sys/fs/binfmt_misc || mount -t binfmt_misc binfmt_misc /proc/sys/fs/binfmt_misc
    # The image's own entry (qemu-user-binfmt, flags OPF).
    cat /usr/lib/binfmt.d/qemu-aarch64.conf > /proc/sys/fs/binfmt_misc/register
fi

cp --sparse=always "$T/disk.img" /scratch/disk.img
LOOP=$(losetup -f -P --show /scratch/disk.img)
sleep 1
grep -H PARTNAME /sys/class/block/"${LOOP#/dev/}"p*/uevent

mkdir -p /mnt/u
mount "${LOOP}p2" /mnt/u
mkdir -p /mnt/u/userdata/android-data/time
echo 0 > /mnt/u/userdata/android-data/time/timekeep
umount /mnt/u

# One test root per run: the ramdisk as built, init patched only to take a
# fake kernel command line and to stop at switch_root.
run_init() { # name cmdline after-script
    name=$1
    R=/run/stone-test-$name
    mkdir -p "$R"
    mount -t tmpfs tmpfs "$R"
    (cd "$R" && cpio -i -d -m --quiet < "$T/ramdisk-boot.cpio")
    echo "$2" > "$R/fake-cmdline"
    cp "$3" "$R/test-after.sh"
    sed -i \
        -e 's|^mount -t proc proc /proc$|&\nmount --bind /fake-cmdline /proc/cmdline|' \
        -e 's|^exec switch_root /newroot "$NEXT_INIT"$|. /test-after.sh; exit 0|' \
        -e 's|^    exec switch_root /recovery /init$|    . /test-after.sh; exit 0|' \
        "$R/init"
    grep -n 'test-after\|fake-cmdline' "$R/init"
    rc=0
    unshare -m --propagation private chroot "$R" /init || rc=$?
    echo "== $name: init exit $rc"
    mkdir -p "$OUT/$name"
    cp -a "$R/tmp/." "$OUT/$name/" 2>/dev/null || true
    umount -l "$R"
}

cat > /run/after-normal.sh << 'EOF'
L=/tmp
echo "TEST: would switch_root to $NEXT_INIT" >> /tmp/report.txt
cat /newroot/proc/self/mountinfo > $L/mountinfo-init.txt
ls -l /newroot/dev/mapper /newroot/dev/disk/by-name > $L/mapper.txt 2>&1
cp -a /newroot/var/log/stone $L/var-log-stone
ls -lR /newroot/usr/lib/droid-vendor-overlay > $L/vendor-overlay.txt 2>&1
cat /newroot/usr/lib/droid-vendor-overlay/etc/camera/camxoverridesettings.txt > $L/camx.txt 2>&1
tail -n 3 /newroot/usr/lib/droid-vendor-overlay/build.prop > $L/build-prop-tail.txt 2>&1
ls -l /newroot/usr/lib/modules/stone > $L/modules.txt 2>&1
chroot /newroot /usr/sbin/dumpe2fs -h "$USERDATA" > $L/dumpe2fs.txt 2>&1
chroot /newroot /usr/bin/date -u > $L/date.txt 2>&1
# What android-mount.service runs at boot, plus its selinux ExecStartPost,
# with systemd's PATH (the init's own PATH is /bin).
chroot /newroot /usr/bin/env PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin \
    /usr/lib/lxc-android/mount-android > $L/mount-android.txt 2>&1
echo "exit $?" >> $L/mount-android.txt
chroot /newroot /usr/bin/mount -o bind /android/system/lib64/libselinux_stubs.so \
    /var/lib/lxc/android/rootfs/vendor/lib64/libselinux_stubs.so >> $L/mount-android.txt 2>&1
echo "selinux bind exit $?" >> $L/mount-android.txt
cat /newroot/proc/self/mountinfo > $L/mountinfo-after.txt
ls /newroot/var/lib/lxc/android/rootfs/vendor/etc/init > $L/container-vendor-init.txt 2>&1
# The container gets /apex by an rbind of the host's /apex at start.
# /apex is a symlink to /android/apex (absolute), so look from inside.
{ ls -l /newroot/var/lib/lxc/android/rootfs/odm
  chroot /newroot /usr/bin/ls -ld /apex
  chroot /newroot /usr/bin/ls /apex/
  echo "vndk.v34 lib64: $(chroot /newroot /usr/bin/ls /apex/com.android.vndk.v34/lib64 | grep -c .) files"
  echo "$(grep -c ' /newroot/android/apex/' /newroot/proc/self/mountinfo) mounts under /android/apex"
} > $L/container-odm-apex.txt 2>&1
cat /newroot/var/lib/lxc/android/rootfs/vendor/etc/camera/camxoverridesettings.txt \
    | grep MultiCamera > $L/container-camx.txt 2>&1
# Clean up for the next run.
umount -R -l /newroot
EOF

cat > /run/after-recovery.sh << 'EOF'
ls -l /recovery/system/bin/init /recovery/init > /tmp/recovery.txt 2>&1
grep -c . /recovery/prop.default >> /tmp/recovery.txt
umount -l /recovery
EOF

N="androidboot.force_normal_boot=1 androidboot.slot_suffix=_b androidboot.mode=normal androidboot.serialno=test"
run_init normal1 "$N" /run/after-normal.sh
dmsetup ls > "$OUT/normal1/dmsetup-ls.txt" 2>&1 || true
dmsetup remove_all || true
# Here the image's arm64 resize2fs runs through qemu-user, which does not
# pass ext4's resize ioctls on ("Kernel does not support online resizing").
# Show that with the same binary on the mounted filesystem, then grow it
# online with the VM's own resize2fs, so normal2 takes the no-resize path.
mount "${LOOP}p2" /mnt/u
mount --bind /dev /mnt/u/dev
mount -t proc proc /mnt/u/proc
{ chroot /mnt/u /usr/sbin/resize2fs "${LOOP}p2" || echo "exit $?"; } > "$OUT/normal1/resize2fs-qemu.txt" 2>&1
umount /mnt/u/proc /mnt/u/dev
{ /sbin/resize2fs "${LOOP}p2" || echo "exit $?"; } > "$OUT/normal1/resize2fs-native.txt" 2>&1
df -B1 /mnt/u >> "$OUT/normal1/resize2fs-native.txt"
umount /mnt/u
run_init normal2 "$N" /run/after-normal.sh
dmsetup remove_all || true
run_init recovery "androidboot.slot_suffix=_b androidboot.serialno=test" /run/after-recovery.sh

e2fsck -fn "${LOOP}p2" > "$OUT/e2fsck.txt" 2>&1 || echo "e2fsck exit $?" >> "$OUT/e2fsck.txt"
losetup -d "$LOOP"
echo "vm-test done"
