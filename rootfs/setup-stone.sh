#!/bin/sh
# stone layer, run in the arm64 chroot after upstream's recipes.
# docs/roadmap-01-rootfs.md item 4.
set -e
log() { echo "stone: $*"; }

GSI_SHA=12d1606e96f161005d4c3df66a8870080639704eaf61221f7b4f2767b0681678
LXC=/var/lib/lxc/android

# Files from the overlays arrive with the build user's ids.
for p in /etc/gbinder.d/90-stone-aidl3.conf /etc/systemd/journald.conf.d \
         /etc/ssh /etc/flash-bootimage \
         /etc/systemd/system.conf.d/60-stone-hybris.conf /etc/environment.d/60-stone-hybris.conf /etc/gst-droid \
         /etc/systemd/system/stone-usbnet.service /etc/systemd/system/stone-netd-stub.service \
         /etc/systemd/system/stone-nr-mode.service /etc/systemd/system/stone-vhci.service \
         /etc/systemd/system/stone-bt-address.service /etc/systemd/system/bluebinder.service.d \
         /etc/systemd/system/stone-bt-autoconnect.service \
         /etc/systemd/system/stone-gnss-netstate.service /etc/systemd/system/stone-gnss-cacert.service \
         /etc/systemd/system/stone-mms-route.service /etc/systemd/system/stone-nfc-panel.service \
         /etc/systemd/system/stone-gpu-governor.service \
         /etc/systemd/system/stone-recorder-observer.service /etc/systemd/system/android-mount.service.d \
         /etc/systemd/system/stone-camera-provider-refresh.service /etc/systemd/system/android-service@hwcomposer.service.d \
         /etc/sysctl.d/60-stone-pid-max.conf /etc/NetworkManager/conf.d/zz-stone-wifi-powersave.conf \
         /etc/NetworkManager/conf.d/stone-wlan1-unmanaged.conf \
         /etc/udisks2/mount_options.conf /etc/geoclue/conf.d/90-stone.conf /etc/systemd/system/geoclue.service.d \
         /etc/systemd/system/timekeeper.service.d \
         /usr/lib/stone /usr/bin/stone-ir /usr/bin/zink-run /etc/ofono/binder.d/20-stone.conf /etc/pulse /etc/alsa/conf.d/50-stone.conf \
         /usr/share/stone /etc/systemd/user/pulseaudio.service.d /etc/udev/rules.d/71-stone-pulseaudio.rules \
         /etc/udev/rules.d/71-stone-bluetooth.rules /etc/udev/rules.d/71-stone-uhid.rules \
         /usr/share/glib-2.0/schemas/20_stone_mobile_power_saver.gschema.override \
         /usr/share/glib-2.0/schemas/20_stone_phosh.gschema.override \
         /etc/systemd/system/ModemManager.service.d /etc/systemd/system/phosh.service.d \
         /etc/systemd/system/nfcd.service.d \
         /etc/systemd/user/stone-call-audio.service /etc/systemd/user/stone-bt-volume.service \
         /usr/lib/droid-vendor-overlay /usr/lib/droidian/device/phosh-notch \
         /usr/lib/droidian/device/preferred-hostname /root/.ssh \
         /etc/udev/rules.d/61-stone-dynparts.rules \
         /etc/apt/preferences.d/50-stone-next /etc/systemd/system/stone-ssh-hostkeys.service; do
    if [ -e "$p" ]; then chown -R root:root "$p"; fi
done
# A personal build (sh rootfs/build.sh) brings the host keys and the computer's
# key in from the build drive; a release build (sh rootfs/build.sh release)
# brings neither, and each phone makes its own host keys on its first boot
# (stone-ssh-hostkeys.service).
if [ -f /root/.ssh/authorized_keys ]; then
    RELEASE=0
    chmod 600 /etc/ssh/ssh_host_*_key
    chmod 644 /etc/ssh/ssh_host_*_key.pub
    chmod 700 /root/.ssh
    chmod 600 /root/.ssh/authorized_keys
else
    RELEASE=1
fi

# 1. The Halium 14 image the phone runs under Ubuntu Touch (UBports CI
#    halium-14.0 build 594; ro.build.display.id ends in "586 test-keys").
#    android-system-gsi-34 is not installed, so no package owns this path;
#    if one ever does, divert it so apt cannot swap the image.
echo "$GSI_SHA  /var/tmp/stone-gsi/android-rootfs.img" | sha256sum -c -
if dpkg -S "$LXC/android-rootfs.img" >/dev/null 2>&1 && \
   ! dpkg-divert --list "$LXC/android-rootfs.img" | grep -q .; then
    dpkg-divert --local --rename --divert "$LXC/android-rootfs.img.droidian" \
        --add "$LXC/android-rootfs.img"
    rm -f "$LXC/android-rootfs.img.droidian"
fi
mkdir -p "$LXC"
mv /var/tmp/stone-gsi/android-rootfs.img "$LXC/android-rootfs.img"
chmod 644 "$LXC/android-rootfs.img"
rmdir /var/tmp/stone-gsi
log "Halium image in place"

# 2. ssh: key login over the USB gadget, for root and the default user.
if ! dpkg -s openssh-server >/dev/null 2>&1; then
    apt-get install -y --no-install-recommends openssh-server
fi
user=$(getent passwd 32011 | cut -d: -f1)
[ -n "$user" ] || user=droidian
home=$(getent passwd "$user" | cut -d: -f6)
install -d -m 700 -o "$user" -g "$user" "$home/.ssh"
if [ "$RELEASE" = 0 ]; then
    install -m 600 -o "$user" -g "$user" /root/.ssh/authorized_keys "$home/.ssh/authorized_keys"
fi
systemctl enable ssh.service stone-ssh-hostkeys.service
systemctl enable stone-usbnet.service
systemctl enable stone-netd-stub.service
systemctl enable stone-nr-mode.service
systemctl enable stone-vhci.service stone-bt-address.service stone-bt-autoconnect.service
systemctl enable stone-gnss-netstate.service stone-gnss-cacert.service
systemctl enable stone-mms-route.service
systemctl enable stone-recorder-observer.service
systemctl enable stone-nfc-panel.service
systemctl enable stone-gpu-governor.service
# Camera video recording: the app writes the microphone into the container's
# /dev/socket/micshm FIFO (media:media, 0660; docs/roadmap-05-hardware.md
# item 15). android-base's adduser.conf leaves android_media out.
usermod -aG android_media "$user"
systemctl --global enable stone-call-audio.service stone-bt-volume.service
# lxc-net builds the lxcbr0 bridge, which the Android container never uses
# (lxc.net.0.type = none). On the way it turns on IPv6 forwarding for every
# interface, then fails on ip6tables nat. Forwarding on means the kernel
# ignores router advertisements on the rmnet links netmgrd sets up
# (docs/roadmap-05-hardware.md item 4).
systemctl mask lxc-net.service
# Single SIM slot: ofono2mm exports every ofono modem at ModemManager1/Modem/0,
# so only one reaches ModemManager, and with both slots it was the empty one
# (docs/roadmap-05-hardware.md item 2). Set Droidian's slot2 file aside.
dpkg-divert --local --rename --divert /etc/ofono/binder.d/10-binder-dual-sim.conf.stone-off \
    --add /etc/ofono/binder.d/10-binder-dual-sim.conf
# PulseAudio's X11 modules (start-pulseaudio-x11, from this autostart entry)
# tie the sound server to Xwayland: when the compositor exits, Xlib's I/O error
# handler ends PulseAudio, and the instance systemd starts in its place while
# the session is going down could come up without the built-in card's sink,
# leaving the null sink as the default (docs/roadmap-05-hardware.md item 32).
# The phone has no use for them (X11 bell, server address on the root window,
# X session management).
dpkg-divert --local --rename --divert /etc/xdg/autostart/pulseaudio.desktop.stone-off \
    --add /etc/xdg/autostart/pulseaudio.desktop
# 20_stone_mobile_power_saver.gschema.override comes from the overlay, after
# the packages' own triggers compiled the schemas.
glib-compile-schemas /usr/share/glib-2.0/schemas
# The device's name for people, as MTP (mtp-server +stone1), Bluetooth and
# Settings show it. The Android properties only have the build's product name
# (lineage_stone). /etc/machine-info is device-chassis-handset's conffile
# (CHASSIS=handset); keep its other lines (docs/roadmap-05-hardware.md item 17).
sed -i '/^PRETTY_HOSTNAME=/d' /etc/machine-info
echo 'PRETTY_HOSTNAME="Redmi Note 12 5G"' >> /etc/machine-info
# Droidian's first-boot script (runonce "hostname", droidian-quirks-hostname)
# names the phone after the vendor's model property, lineage_stone, pretty
# name included, unless the adaptation ships
# /usr/lib/droidian/device/preferred-hostname (the overlay's: "Redmi Note 12
# 5G"; hostnamectl derives the static name RedmiNote125G). The script also
# replaces the old hostname in /etc/hosts with the new one, spaces and all:
# give /etc/hosts the final line now, so it finds nothing to replace
# (docs/roadmap-06-release.md item 7).
sed -i '/^127\.0\.[01]\.1[[:space:]]/{/localhost/!d}' /etc/hosts
printf '127.0.1.1\tRedmiNote125G\n' >> /etc/hosts

# The clock's floor: systemd moves the clock to at least this file's time at
# boot. Without it, the floor is systemd's own build date (2025), and this
# phone's RTC counts from 1970 (timekeeper.service.d/50-stone-first-boot.conf).
touch /usr/lib/clock-epoch

# 3. e2fsprogs. Droidian keeps fsck and resize2fs in its initramfs, so the root
#    filesystem has none. stone's boot/init grows the filesystem with the root
#    filesystem's resize2fs instead (docs/roadmap-02-boot.md item 4).
if ! dpkg -s e2fsprogs >/dev/null 2>&1; then
    apt-get install -y --no-install-recommends e2fsprogs
fi
# The memory card's filesystems: without them udisks can neither check nor
# format a FAT or exFAT card (the kernel mounts both), and cards over 32 GB
# come as exFAT (docs/roadmap-05-hardware.md item 18).
apt-get install -y --no-install-recommends dosfstools exfatprogs

# A release image must not carry anything every phone would then share:
# - the host keys openssh-server's postinst made in the chroot;
# - the machine ID (NetworkManager's DHCP and IPv6 identifiers, the journal's
#   directory). An empty /etc/machine-id makes systemd write a new one on the
#   first boot, without the "first boot" presets an "uninitialized" one would
#   apply. D-Bus reads it through the usual link.
if [ "$RELEASE" = 1 ]; then
    rm -f /etc/ssh/ssh_host_*
    : > /etc/machine-id
    ln -sf /etc/machine-id /var/lib/dbus/machine-id
    log "release build: no ssh keys and no machine ID in the image"
fi

# 4. Build record. (The root filesystem fixes are rootfs-fixes.sh, a
#    separate action.)
mkdir -p /usr/share/stone
{
    echo "built $(date -u +%Y-%m-%dT%H:%MZ)$( [ "$RELEASE" = 1 ] && echo ', release build')"
    cat /etc/os-release 2>/dev/null | grep -E '^(PRETTY_NAME|VERSION)='
    echo "Halium image sha256 $GSI_SHA"
    dpkg-query -W -f '${Package} ${Version}\n' 'adaptation-hybris-*' \
        'droidian-quirks-api*' droidian-quirks-device lxc-android \
        droidian-apex-manager libhybris libgbinder libgbinder-radio ofono \
        ofono-binder-plugin ofono-binder-plugin-ext-qti python3-gbinder \
        bluebinder phosh phoc libwlroots12a sensorfw-qt6 openssh-server e2fsprogs \
        2>/dev/null
    echo "stone's own builds (rootfs/stone-debs.lock):"
    dpkg-query -W -f '${Package} ${Version}\n' | grep -E '(stone|^mesa-vulkan-turnip-kgsl )'
} > /usr/share/stone/build-info.txt
cat /usr/share/stone/build-info.txt
