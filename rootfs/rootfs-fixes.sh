#!/bin/sh
# Root filesystem fixes still needed at api34 (docs/roadmap-01-rootfs.md
# item 3). Numbers follow the first attempt's list in docs/feasibility.md.
set -e
log() { echo "stone fix: $*"; }

# 1. super: map the booted slot, not metadata slot 0.
if ! dpkg-divert --list /usr/sbin/parse-android-dynparts | grep -q .; then
    dpkg-divert --local --rename --divert /usr/sbin/parse-android-dynparts.droidian \
        --add /usr/sbin/parse-android-dynparts
fi
install -m 755 /usr/lib/stone/parse-android-dynparts /usr/sbin/parse-android-dynparts
log "parse-android-dynparts reads the booted slot"

# 2 and 4. The Android mount points, /android/data included (the container
#    binds it as /data). The rootfs is the userdata partition itself, so
#    /android/data is persistent as it is.
for d in data system vendor odm product system_ext apex metadata vendor_dlkm; do
    mkdir -p "/android/$d"
done
mkdir -p /apex /odm /vendor_dlkm /mnt/vendor/persist
log "/android/* and the bind targets exist"

# 3. lxc.arch: lxc-android 1:40 still writes armhf. The container's init is
#    aarch64; UT's working config on this phone has no lxc.arch at all.
#    /var/lib/lxc/android/config is not a conffile, so divert it: an
#    lxc-android upgrade then lands in config.droidian and is not lost.
CFG=/var/lib/lxc/android/config
if ! dpkg-divert --list "$CFG" | grep -q .; then
    dpkg-divert --local --rename --divert "$CFG.droidian" --add "$CFG"
    cp -p "$CFG.droidian" "$CFG"
fi
sed -i '/^lxc\.arch *=/d' "$CFG"
log "lxc.arch removed from $CFG"

# 5. Binder nodes in the container: not changed. The Halium 14 image's own
#    init makes them, and UT runs the same image with the same binderfs
#    entry. Check at stage 4.
# 6. journald: overlay etc/systemd/journald.conf.d/99-stone-persistent.conf.
# 7. phosh's [Install]: only mattered with hwcomposer masked. Not changed.
# 8. Space: the image is written ~1 GiB larger than its contents and grown to
#    the whole userdata partition at stage 3.
